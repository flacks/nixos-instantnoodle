# The existing SwitchRoot implementation remains responsible for real UDev
# teardown, API mount moves and PID-1 exec. Only its generation selection is
# replaced. The original fixture guard's unconditional run rejection stays
# intact everywhere else.
module PhysicalRootSelection
  include VerifiedFixtureSelection
  def run
    raise "physical root not armed" unless @physical_root_armed
    check_verified_fixture
    Tasks::Splash.instance.quit("Physical verified-root diagnostic")
    @physical_root_original_run.call
  end
  def arm_physical_root
    @physical_root_armed = true
  end
end

class Tasks::PhysicalRootFixture < SingletonTask
  AVB_ROOT = '/run/mobile-physical-avb'

  def prepare_handoff_devices
    # Stage 2 uses Bash process substitution before systemd populates /dev.
    # The physical handoff moves stage 1's devtmpfs, which lacks these links.
    {'fd' => '/proc/self/fd', 'stdin' => '/proc/self/fd/0',
     'stdout' => '/proc/self/fd/1', 'stderr' => '/proc/self/fd/2'}.each do |name, target|
      path = '/dev/' + name
      if File.symlink?(path)
        raise 'unexpected handoff device link: ' + path unless File.readlink(path) == target
      else
        raise 'unexpected handoff device: ' + path if File.exist?(path)
        File.symlink(target, path)
      end
    end
  end

  def capture(*args)
    command = args.map { |a| "'" + a.to_s.gsub("'") { "'\\''" } + "'" }.join(' ')
    output = `#{command}`
    raise "physical command rejected: #{args.first}" unless $?.exitstatus == 0
    output.strip
  end

  def snapshot_avb(policy)
    # Snapshot the current boot BEFORE the host overwrites it with recovery.
    # This attributes the tested bytes; it cannot prove running-kernel trust.
    FileUtils.mkdir_p(AVB_ROOT)
    System.run('dd', 'if=' + policy['recovery_device'], 'of=' + AVB_ROOT + '/boot_a.img',
               'bs=4194304', 'count=' + (policy['recovery_bytes'] / 4194304).to_s, 'iflag=direct')
    raise 'short boot snapshot' unless File.size(AVB_ROOT + '/boot_a.img') == policy['recovery_bytes']
    metadata = '/mnt/mobile-physical-root.vbmeta'
    raise 'invalid detached metadata' unless File.file?(metadata) && !File.symlink?(metadata) &&
      File.size(metadata) > 0 && File.size(metadata) <= 32768
    System.run('timeout', '10', 'dd', 'if=' + metadata, 'of=' + AVB_ROOT + '/vbmeta_a.img',
               'bs=32768', 'count=1')
    # Pin the actual image inode for both libavb's size check and the loop.
    image = '/mnt' + policy['image'].join('')
    raise 'invalid root image' unless image.match(%r{\A/mnt/nix/store/[a-z0-9]{32}-[a-z0-9._-]+/root.img\z})
    File.write(AVB_ROOT + '/stage2_a.img', '')
    System.run('mount', '--bind', image, AVB_ROOT + '/stage2_a.img')
    System.run('mount', '-o', 'remount,bind,ro,nosuid,nodev,noexec', AVB_ROOT + '/stage2_a.img')
  end

  def signed_plan(policy)
    # Copy from the initrd immediately before verification, never from data.
    System.run('cp', '/etc/mobile-physical-owner.avbpubkey', AVB_ROOT + '/owner.avbpubkey')
    plan = JSON.parse(capture('timeout', '30', 'verify', AVB_ROOT,
                              AVB_ROOT + '/owner.avbpubkey', policy['rollback_floor'].to_s))
    raise 'AVB plan rejected' unless plan['result'] == 'OK'
    # The C verifier already restricts descriptors/geometry and JSON grammar.
    # All execution choices below come from this authenticated output.
    policy['generation'] = [plan['generation']]
    policy['root_hash'] = plan['root_hash']
    policy['data_blocks'] = plan['data_bytes'] / 4096
    policy['data_bytes'] = plan['tree_offset']
    policy['salt'] = plan['salt']
    plan
  end

  def recover_rejected(recovery_verified, boot_id, policy, task, error)
    # Reboot is safe only after this run independently verified the restored
    # normal boot partition and profile. Never loop back into an unproven boot.
    raise 'unverified rejection recovery' unless recovery_verified == true && STAGE == 1 && Process.pid == 1
    # The diagnostic kernel explicitly enables this privileged interface.
    # Do not use PID-1 exit: that recovery path failed its physical fault test.
    raise 'emergency recovery unavailable' unless File.exist?('/proc/sysrq-trigger')
    begin
      File.write('/run/mobile-physical-rejected.json', {
        boot_id: boot_id, recovery_verified: true, error: error.to_s,
        handoff_armed: task.instance_variable_get(:@physical_root_armed) == true,
        generation_selected: task.instance_variable_get(:@verified_fixture_init) != nil,
        mapper_created: File.exist?('/dev/mapper/mobile-root-fixture'),
        old_root_moved: File.exist?('/run/mobile-physical-media'),
        avb: policy['avb'] || false, automatic_recovery: true,
        observation_seconds: 5, reboot_grace_seconds: 30, emergency_recovery: 'sysrq-b',
      }.to_json)
    rescue => receipt_error
      log('MOBILE_PHYSICAL_RECEIPT_FAILED: ' + receipt_error.to_s)
    end
    log('MOBILE_PHYSICAL_REJECTED: automatic return to verified normal boot in 5 seconds')
    # A fixed RAM-only observation window; no host acknowledgement is needed.
    sleep(5)
    begin
      # BusyBox normally syncs before rebooting. Keep PID 1 independent of a
      # stuck sync or failed helper so the emergency reset remains reachable.
      System.spawn('/mobile-physical-busybox', 'reboot', '-f')
    rescue => reboot_error
      log('MOBILE_PHYSICAL_REBOOT_FAILED: ' + reboot_error.to_s)
    end
    deadline = Process.clock_gettime(Process::CLOCK_MONOTONIC) + 30
    sleep(0.1) while Process.clock_gettime(Process::CLOCK_MONOTONIC) < deadline
    begin
      File.write('/run/mobile-physical-emergency-return', boot_id + "\n")
    rescue => marker_error
      log('MOBILE_PHYSICAL_EMERGENCY_MARKER_FAILED: ' + marker_error.to_s)
    end
    log('MOBILE_PHYSICAL_EMERGENCY_RETURN: reboot helper did not reset; requesting SysRq reset')
    sleep(1)
    File.write('/proc/sysrq-trigger', 'b')
    raise 'emergency reset returned'
  end

  def initialize
    # Depend on the complete original boot target, including root submounts,
    # real UDev and USB. Attach to the task itself to avoid a target cycle.
    add_dependency(:Target, :SwitchRoot)
    add_dependency(:Task, Tasks::Splash.instance)
    task = Tasks::SwitchRoot.instance
    # MRuby 2.1.2 can collect an alias's environment during minor GC, losing
    # its target class (upstream mruby/mruby#5534). Hold the original bound
    # method as a normal GC-traced object before extending this instance.
    task.instance_variable_set(:@physical_root_original_run, task.method(:run))
    task.extend(PhysicalRootSelection)
    task.add_dependency(:Task, self)
  end

  def run
    raise "physical stage-1 PID 1 required" unless STAGE == 1 && Process.pid == 1
    policy = JSON.parse(File.read('/etc/mobile-physical-root-policy.json'))
    task = Tasks::SwitchRoot.instance
    # Check boot-context overrides without giving the live task a generation.
    guard = Tasks::SwitchRoot.allocate
    guard.extend(VerifiedFixtureSelection)
    guard.verified_fixture(policy['recovery_system'].join('') + '/init', stage: STAGE,
                           cmdline: System.cmdline, recovery: Hal::Recovery.wants_recovery?)
    guard.check_verified_fixture
    device = policy['recovery_device']
    raise 'invalid recovery device' unless device.match(%r{\A/dev/disk/by-partlabel/boot_[ab]\z})
    snapshot_avb(policy) if policy['avb']
    boot_id = File.read('/proc/sys/kernel/random/boot_id').strip
    File.write('/run/mobile-physical-waiting', boot_id + "\n")
    log('MOBILE_PHYSICAL_WAIT: restore normal boot image over USB, then release gate')
    deadline = Process.clock_gettime(Process::CLOCK_MONOTONIC) + 600
    until File.exist?('/run/mobile-physical-release')
      raise "physical recovery gate timed out" if Process.clock_gettime(Process::CLOCK_MONOTONIC) >= deadline
      sleep(0.2)
    end
    raise "wrong boot release" unless File.read('/run/mobile-physical-release').strip == boot_id
    File.delete('/run/mobile-physical-release')
    raise "invalid recovery device" unless device.match(%r{\A/dev/disk/by-partlabel/boot_[ab]\z})
    raise "invalid recovery hash" unless policy['recovery_hash'].match(%r{\A[0-9a-f]{64}\z})
    # These arguments originate in the initrd policy, never in mutable state.
    size = `blockdev --getsize64 #{device}`
    raise "recovery geometry" unless $?.exitstatus == 0 && size.strip.to_i == policy['recovery_bytes']
    digest = `sha256sum #{device}`
    raise "normal recovery image not restored" unless $?.exitstatus == 0 && digest.split.first == policy['recovery_hash']
    generation = Tasks::SwitchRoot::NixOSGeneration.new('/nix/var/nix/profiles/system')
    raise "normal recovery profile changed" unless generation.path(nil, readlink: true) == policy['recovery_system'].join('')
    recovery_verified = true
    raise "previous diagnostic receipt exists" if File.exist?('/mnt/mobile-physical-root-report.json')
    avb_plan = signed_plan(policy) if policy['avb']
    init = policy['generation'].join('')
    task.verified_fixture(init, stage: STAGE, cmdline: System.cmdline,
                          recovery: Hal::Recovery.wants_recovery?)
    task.check_verified_fixture

    # Remove the normal store self-bind before moving the old root under /run.
    # Reject additional descendants rather than carrying unknown startup mounts.
    descendants = File.read('/proc/self/mountinfo').split("\n").map { |l| l.split[4] }.select { |p| p.start_with?('/mnt/') }
    raise "unexpected old-root submount" unless (descendants - ['/mnt/nix/store']).empty?
    System.run('umount', '/mnt/nix/store') if descendants.include?('/mnt/nix/store')
    FileUtils.mkdir_p('/run/mobile-physical-media')
    System.run('mount', '--make-rprivate', '/')
    System.run('mount', '--move', '/mnt', '/run/mobile-physical-media')
    System.run('mount', '-o', 'remount,rw,nosuid,nodev,noexec', '/run/mobile-physical-media')
    image = policy['avb'] ? AVB_ROOT + '/stage2_a.img' : '/run/mobile-physical-media' + policy['image'].join('')
    unless policy['avb']
      raise "invalid image path" unless image.match(%r{\A/run/mobile-physical-media/nix/store/[a-z0-9]{32}-[a-z0-9._-]+/root.img\z})
    end
    loopdev = capture('losetup', '--find', '--show', '--read-only', image)
    raise "root image loop" unless loopdev.match(%r{\A/dev/loop[0-9]+\z})
    System.run('veritysetup', 'open', loopdev, 'mobile-root-fixture', loopdev, policy['root_hash'],
               '--no-superblock', '--format=1', '--hash=sha256', '--salt=' + (policy['salt'] || '64' * 32),
               '--data-block-size=4096', '--hash-block-size=4096',
               '--data-blocks=' + policy['data_blocks'].to_s,
               '--hash-offset=' + policy['data_bytes'].to_s)
    System.run('dd', 'if=/dev/mapper/mobile-root-fixture', 'of=/dev/null', 'bs=1048576')
    System.run('mount', '-t', 'squashfs', '-o', 'ro,nosuid,nodev', '/dev/mapper/mobile-root-fixture', '/mnt')
    raise "verified generation mismatch" unless File.read('/mnt/mobile-root-generation').strip == init
    root_device = `exec-proof device /dev/mapper/mobile-root-fixture`.strip
    raise "mapped device inspection" unless $?.exitstatus == 0
    System.run({'MOBILE_FIXTURE_ROOT_DEVICE' => root_device}, 'exec-proof', 'before', init)
    ['etc', 'var', 'tmp', 'bin', 'usr', 'home', 'root', 'lib', 'srv', 'nix/var'].each do |part|
      System.run('mount', '-t', 'tmpfs', '-o', 'mode=0755,nosuid,nodev,size=128M', 'tmpfs', '/mnt/' + part)
    end
    System.run('chmod', '1777', '/mnt/tmp')
    prepare_handoff_devices
    File.write('/run/mobile-physical-handoff.json', {
      boot_id: boot_id, pid_namespace: File.readlink('/proc/1/ns/pid'),
      recovery_verified: true, real_udev: true, generation: init,
      recovery_hash: policy['recovery_hash'], root_hash: policy['root_hash'],
      avb_plan: avb_plan,
    }.to_json)
    File.write('/old-root-only', "physical diagnostic\n")
    task.arm_physical_root
    log('MOBILE_PHYSICAL_READY: entering real Mobile SwitchRoot')
  rescue => error
    if recovery_verified
      recover_rejected(recovery_verified, boot_id, policy, task, error)
    end
    raise error
  end
end
