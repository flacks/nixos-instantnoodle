class Tasks::BootTrustFixture < SingletonTask
  def initialize
    add_dependency(:Mount, "/run")
    add_dependency(:Mount, "/dev")
    add_dependency(:Mount, "/proc")
    add_dependency(:Mount, "/sys")
    add_dependency(:Target, :Environment)
    # libdevmapper's udev synchronization needs the daemon running first.
    add_dependency(:Task, Tasks::UDev.instance)
    Targets[:SwitchRoot].add_dependency(:Task, self)
  end

  def run
    FileUtils.mkdir_p("/run/log")
    executable = File.exist?("/etc/mobile-exec-fixture.json")
    # A failed/timeout self-test aborts this canary boot through System.failure.
    # Success resumes the existing, explicitly unverified writable-root boot.
    System.run("unshare", "--mount", "--propagation", "private",
               "timeout", "-k", "2", executable ? "45" : "20", LOADER, "/applets/mobile-stage1-trust.mrb")
  rescue => error
    # The child owns a private mount namespace. Once timeout has killed its
    # process group, remove any remaining global mapper/loop resources before
    # propagating the failure. Never resume the normal boot on a failed test.
    System.run("veritysetup", "close", "mobile-stage1-trust-fixture") if
      File.exist?("/dev/mapper/mobile-stage1-trust-fixture")
    loops = ""
    if File.exist?("/run/mobile-stage1-trust-fixture/stage2_a.img")
      loops = `losetup --associated /run/mobile-stage1-trust-fixture/stage2_a.img --output NAME --noheadings`
      raise "Could not inspect fixture loops" unless $?.exitstatus == 0
    end
    loops.split.each do |device|
      raise "Invalid fixture loop" unless device.match(%r{\A/dev/loop[0-9]+\z})
      System.run("losetup", "--detach", device)
    end
    System.run("rm", "-rf", "/run/mobile-stage1-trust-fixture")
    raise error
  end
end
