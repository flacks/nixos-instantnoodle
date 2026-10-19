# Appended only for the opt-in executable matrix. The original 39 checks run
# first; their regular selector still rejects all executable handoffs.
module Stage1Fixture
  def run_executable
    started = Process.clock_gettime(Process::CLOCK_MONOTONIC)
    fixtures = ENV['MOBILE_TRUST_FIXTURES'] || '/etc/mobile-boot-trust-fixtures'
    report = ENV['MOBILE_TRUST_REPORT'] || '/run/log/mobile-stage1-trust.json'
    tools = JSON.parse(File.read(ENV['MOBILE_TRUST_EXEC_CONFIG'] || '/etc/mobile-exec-fixture.json'))
    original = JSON.parse(@report.to_json)
    original['passed'] = false
    File.write(report, original.to_json + "\n")
    proofs = []
    assert(!File.exist?(ROOT) && !File.exist?(MAPPER), 'executable resources already exist')
    Dir.mkdir(ROOT, 0700)
    begin
      assert(command('findmnt', '-n', '-o', 'FSTYPE', '-T', ROOT) == 'tmpfs', 'RAM fixtures required')
      Dir.mkdir(TARGET)
      ['boot_a.img', 'owner.avbpubkey'].each { |name| command('cp', fixtures + '/' + name, ROOT + '/' + name) }
      command('cp', fixtures + '/exec-stage2.img', ROOT + '/stage2_a.img')
      [
        ['good', 'normal', nil],
        ['symlink', 'normal', nil],
        ['interpreter', 'normal', "can't execute"],
        ['library', 'normal', 'libc-fixture-absent.so'],
        ['missing', 'normal', 'missing or foreign object'],
        ['good', 'shadow', 'missing or foreign object'],
        ['good', 'shadow-library', 'shadow mount beneath verified root'],
        ['good', 'wrong-device', 'wrong root device'],
      ].each do |name, variant, error|
        command('cp', fixtures + '/exec-' + name + '.img', ROOT + '/vbmeta_a.img')
        plan = JSON.parse(command('verify', ROOT, ROOT + '/owner.avbpubkey', '42'))
        outcome = consume(plan) do
          expected = command(tools['runtime'] + '/bin/exec-proof', 'device', MAPPER)
          output, status = capture('unshare', '--mount', '--pid', '--fork', '--kill-child', '--propagation', 'private',
            'sh', tools['launcher'], TARGET, tools['runtime'], tools['child'], plan['generation'], expected, variant)
          if error
            assert(status != 0 && !output.include?('"executed":true'), "unexpected execution: #{name}/#{variant}")
            assert(File.read(ROOT + '/command.stderr').include?(error), "wrong rejection: #{name}/#{variant}: #{File.read(ROOT + '/command.stderr')}")
            passed("executable #{name}/#{variant} rejected without fallback")
          else
            assert(status == 0, "handoff failed: #{File.read(ROOT + '/command.stderr')}")
            proof = JSON.parse(output)
            assert(proof['executed'] && proof['pid'] == 1 && proof['generation'] == plan['generation'] &&
              proof['root_device'] == expected.to_i && proof['verified_file_mappings'] >= 3 && proof['shell'] == 'dash', 'incomplete execution proof')
            proofs << proof
            passed("#{name}: pinned SwitchRoot executes signed init, shell, ELF loader and libc as PID 1")
          end
          'executed-fixture'
        end
        assert(outcome == 'executed-fixture', 'fixture failed before executable checks')
      end
      command('cp', fixtures + '/exec-good.img', ROOT + '/vbmeta_a.img')
      plan = JSON.parse(command('verify', ROOT, ROOT + '/owner.avbpubkey', '42'))
      File.open(ROOT + '/stage2_a.img', 'r+b') do |file|
        file.seek(8192)
        value = file.read(1).getbyte(0)
        file.seek(8192)
        file.write((value ^ 1).chr)
      end
      assert(consume(plan) { raise 'corruption reached execution' } == 'verity', 'corrupt executable accepted')
      passed('executable image corruption rejected before entering PID namespace')
      assert(!File.exist?(MAPPER), 'executable mapper leaked')
      assert(command('losetup', '--associated', ROOT + '/stage2_a.img').empty?, 'executable loop leaked')
    ensure
      assert(!File.exist?(MAPPER), 'executable cleanup incomplete')
      command('rm', '-rf', ROOT)
    end
    original['tests'] = @results.length
    original['passed'] = true
    original['execution_proofs'] = proofs
    original['results'] = @results
    original['seconds'] += Process.clock_gettime(Process::CLOCK_MONOTONIC) - started
    original['executable_fixture'] = true
    original['scope'] = 'Disposable executable generation only; modeled lock/rollback; normal phone root unverified; no key release'
    File.write(report, original.to_json + "\n")
    puts "#{@results.length} stage-1 checks passed including isolated executable handoff; RAM resources removed."
  end
end
Stage1Fixture.run_executable
