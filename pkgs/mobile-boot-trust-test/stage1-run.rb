# This runs with the real stage-1 MRuby loader, or Ruby for host verification.
# All writable images and mounts are private disposable RAM fixtures.
module Stage1Fixture
  extend self
  ROOT = "/run/mobile-stage1-trust-fixture"
  NAME = "mobile-stage1-trust-fixture"
  MAPPER = "/dev/mapper/#{NAME}"
  TARGET = "#{ROOT}/mount"
  class UnexpectedAccess < StandardError; end

  def capture(*args)
    # All arguments are controlled fixture/tool paths; still quote each one.
    command = args.map { |a| "'" + a.to_s.gsub("'") { "'\\''" } + "'" }.join(" ")
    output = `#{command} 2>#{ROOT}/command.stderr`
    [output, $?.exitstatus]
  end

  def command(*args)
    output, status = capture(*args)
    raise "#{args.first}: status #{status}: #{File.read(ROOT + '/command.stderr')}" unless status == 0
    output.strip
  end

  def assert(value, message)
    raise message unless value
  end

  def passed(name)
    @results << {test: name, passed: true}
  end

  def rejected(name)
    begin
      yield
    rescue VerifiedFixtureSelection::Rejected
      passed(name)
      return
    end
    raise "Unexpected acceptance: #{name}"
  end

  def selector(init = nil, **context)
    object = Tasks::SwitchRoot.allocate
    object.extend(VerifiedFixtureSelection)
    object.verified_fixture(init, **context) if init
    object
  end

  def selections(init)
    object = selector(init)
    assert(object.selected_generation.path("init") == init, "wrong selected generation")
    assert(!object.will_kexec?, "unexpected kexec")
    passed("signed generation selected without profile or registration discovery")
    object.instance_variable_set(:@selected_generation, Tasks::SwitchRoot::NixOSGeneration.new("/unverified"))
    assert(object.selected_generation.path("init") == init, "unverified cache reused")
    passed("unverified cached selection ignored")
    assert(selector(init, cmdline: ["init=/init"]).default_selection_path == File.dirname(init), "quirky init")
    passed("single init=/init device quirk accepted")
    [
      ["unsigned init override", {cmdline: ["init=/unverified/init"]}],
      ["matching init override also rejected", {cmdline: ["init=" + init]}],
      ["duplicate init quirk rejected", {cmdline: ["init=/init", "init=/init"]}],
      ["generation override", {cmdline: ["mobile-nixos.generation=/unverified"]}],
      ["empty generation override", {cmdline: ["mobile-nixos.generation="]}],
      ["kexec flag", {cmdline: ["mobile-nixos.kexec=yes"]}],
      ["stage-0", {stage: 0}],
      ["recovery request", {recovery: true}],
    ].each do |name, context|
      [:default_selection_path, :selected_generation, :will_kexec?].each do |entry|
        rejected("#{name}: #{entry}") { selector(init, **context).send(entry) }
      end
    end
    rejected("missing verified plan has no fallback") { selector.selected_generation }
    rejected("profile enumeration disabled") { object.generate_selection }
    rejected("recovery picker disabled") { object.choose_generation }
    rejected("direct kexec disabled") { object.kexec_in_generation(object.selected_generation) }
    rejected("optional generation file has no fallback") { object.generation_file("kernel", missing_allowed: true) }
    rejected("fixture cannot execute switch_root") { object.run }
    rejected("generation path traversal") { selector("/nix/store/" + "0" * 32 + "-x/../init") }
  end

  def consume(plan)
    loop_device = nil
    opened = false
    mounted = false
    begin
      loop_device = command("losetup", "--find", "--show", "--read-only", ROOT + "/stage2_a.img")
      assert(loop_device.match(%r{\A/dev/loop[0-9]+\z}), "invalid loop")
      command("veritysetup", "open", loop_device, NAME, loop_device, plan["root_hash"],
              "--no-superblock", "--format=1", "--hash=sha256", "--data-block-size=4096",
              "--hash-block-size=4096", "--data-blocks=#{plan['data_bytes'] / 4096}",
              "--hash-offset=#{plan['tree_offset']}", "--salt=#{plan['salt']}")
      opened = true
      table = command("dmsetup", "table", NAME).split
      assert(table.length == 13 && table[0, 4] == ["0", (plan['data_bytes'] / 512).to_s, "verity", "1"] &&
        table[9, 4] == [(plan['tree_offset'] / 4096).to_s, "sha256", plan['root_hash'], plan['salt']], "unsafe table")
      assert(command("blockdev", "--getro", MAPPER) == "1", "writable mapper")
      _, status = capture("dd", "if=#{MAPPER}", "of=/dev/null", "bs=4096")
      if status != 0
        assert(command("dmsetup", "status", NAME).split[3] == "C", "expected verity corruption")
        return "verity"
      end
      command("mount", "-t", "squashfs", "-o", "ro,nodev,nosuid,noexec", MAPPER, TARGET)
      mounted = true
      return yield if block_given?
      marker, status = capture("read-generation", TARGET, plan["generation"])
      assert(status == 0 || status == 1, "unexpected generation reader status")
      return "generation" if status == 1
      assert(marker == "fixture generation A\n", "wrong fixture content")
      # Only the successful read from the authenticated mount grants readiness.
      selections(plan["generation"])
      "accepted"
    ensure
      command("umount", TARGET) if mounted
      command("veritysetup", "close", NAME) if opened
      command("losetup", "--detach", loop_device) if loop_device
    end
  end

  def run
    @results = []
    started = Process.clock_gettime(Process::CLOCK_MONOTONIC)
    fixtures = ENV["MOBILE_TRUST_FIXTURES"] || "/etc/mobile-boot-trust-fixtures"
    report = ENV["MOBILE_TRUST_REPORT"] || "/run/log/mobile-stage1-trust.json"
    assert(!File.exist?(ROOT) && !File.exist?(MAPPER), "fixture resources already exist")
    # These are public build-time fixtures, with no signing key or runtime
    # secret. Unlike the key-generating matrix, this does not require swap off.
    assert(File.readlink('/proc/self/ns/mnt') != File.readlink('/proc/1/ns/mnt'), "private mount namespace required")
    Dir.mkdir(ROOT, 0700)
    begin
      assert(command("findmnt", "-n", "-o", "FSTYPE", "-T", ROOT) == "tmpfs", "RAM fixtures required")
      Dir.mkdir(TARGET)
      ["boot_a.img", "stage2_a.img", "vbmeta_a.img", "owner.avbpubkey"].each do |name|
        command("cp", File.join(fixtures, name), File.join(ROOT, name))
      end
      plan = JSON.parse(command("verify", ROOT, ROOT + "/owner.avbpubkey", "42"))
      assert(plan["result"] == "OK", "metadata rejection")
      assert(consume(plan) == "accepted", "intact fixture rejected")
      passed("AVB to kernel verity to stage-1 generation selection")
      output, status = capture("verify", ROOT, ROOT + "/owner.avbpubkey", "43")
      assert(status == 1 && JSON.parse(output).keys == ["result"], "rollback rejection exposed plan")
      passed("modeled rollback rejection creates no mount or selection")
      # Damage after AVB verification, before a fresh mapper, to exclude a
      # stale warm-cache success. This byte is in SquashFS data, not metadata.
      File.open(ROOT + "/stage2_a.img", "r+b") do |file|
        file.seek(8192)
        value = file.read(1).getbyte(0)
        file.seek(8192)
        file.write((value ^ 1).chr)
      end
      assert(consume(plan) == "verity", "damaged data reached generation lookup")
      passed("post-AVB data corruption rejected before generation selection")
      command("cp", fixtures + "/stage2_a.img", ROOT + "/stage2_a.img")
      command("cp", fixtures + "/missing.img", ROOT + "/vbmeta_a.img")
      missing = JSON.parse(command("verify", ROOT, ROOT + "/owner.avbpubkey", "42"))
      assert(consume(missing) == "generation", "absent generation accepted")
      rejected("missing signed generation cannot fall back") { selector.selected_generation }
      passed("signed absent generation rejected after verified mount")
      assert(!File.exist?(MAPPER), "mapper leaked")
      assert(command("losetup", "--associated", ROOT + "/stage2_a.img").empty?, "loop leaked")
    ensure
      # No lazy/forced unmount: a cleanup error is a test failure.
      assert(!File.exist?(MAPPER), "mapper cleanup incomplete")
      command("rm", "-rf", ROOT)
    end
    elapsed = Process.clock_gettime(Process::CLOCK_MONOTONIC) - started
    @report = {
      passed: true, tests: @results.length, results: @results, seconds: elapsed,
      kernel: `uname -r`.strip, boot_id: File.read('/proc/sys/kernel/random/boot_id').strip,
      fixtures_removed: !File.exist?(ROOT), running_boot_authenticated: false,
      runtime_signing_keys: false,
      scope: "Synthetic stage-1 self-test; modeled lock/rollback; no init execution or key release",
    }
    File.write(report, @report.to_json + "\n")
    puts "#{@results.length} stage-1 fixture checks passed; RAM resources removed (#{elapsed}s)."
  end
end

# These would read the writable root in the unguarded stage-1 implementation.
# They must never run in the fixture selector; keep their exceptions distinct
# from expected policy rejections so an accidental access cannot pass a test.
class << Tasks::SwitchRoot::NixOSGeneration
  def default_generation; raise Stage1Fixture::UnexpectedAccess, "profile fallback"; end
  def generations; raise Stage1Fixture::UnexpectedAccess, "profile discovery"; end
end

class << File
  alias fixture_original_exist? exist?
  alias fixture_original_read read
  def exist?(path)
    raise Stage1Fixture::UnexpectedAccess, "writable root lookup" if path.start_with?("/mnt/")
    fixture_original_exist?(path)
  end
  def read(path, *args)
    raise Stage1Fixture::UnexpectedAccess, "writable root read" if path.start_with?("/mnt/")
    fixture_original_read(path, *args)
  end
end

Stage1Fixture.run
