# Compile after the real SwitchRoot, splash, progress and fixture sources.

GC.start
GC.start
Tasks::PhysicalRootFixture.instance
task = Tasks::SwitchRoot.instance
task.verified_fixture('/nix/store/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-probe/init')
task.arm_physical_root
200000.times { |i| i.to_s * 32 }
Progress.start
$handoffs = 0
$teardowns = 0
$moves = []
30.times do |iteration|
  pid = Kernel.spawn(PROBE_SLEEP, '0.2')
  Tasks::Splash.instance.instance_variable_set(:@pid, pid)
  500.times { |i| Progress.update({progress: i % 100, label: 'allocation pressure ' + i.to_s}) }
  task.run
  raise 'handoff count' unless $handoffs == iteration + 1
  raise 'udev count' unless $teardowns == iteration + 1
  expected = ['/proc','/sys','/dev','/run'].map { |p| [p, '/mnt'+p] }
  raise 'mount moves' unless $moves == expected
  $moves = []
  20000.times { |i| i.to_s * 32 }
end
# The separate selection-only fixture must still refuse execution.
rejections = 0
def expect_rejected(message)
  begin
    yield
  rescue StandardError => error
    raise "wrong rejection: #{error}" unless error.to_s == message
    return
  end
  raise "expected rejection: #{message}"
end
probe = Tasks::SwitchRoot.allocate
probe.extend(VerifiedFixtureSelection)
probe.verified_fixture('/nix/store/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-probe/init')
expect_rejected('fixture selection only; switch_root is not qualified') { probe.run }
rejections += 1

task.instance_variable_set(:@physical_root_armed, false)
expect_rejected('physical root not armed') { task.run }
rejections += 1
task.arm_physical_root
[
  [{stage: 0}, 'stage-0 is not qualified'],
  [{recovery: true}, 'recovery is not qualified'],
  [{cmdline: ['init=/unverified']}, 'init override'],
  [{cmdline: ['mobile-nixos.generation=/unverified']}, 'generation override'],
  [{cmdline: ['mobile-nixos.kexec=yes']}, 'kexec is not qualified'],
].each do |options, reason|
  task.verified_fixture('/nix/store/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-probe/init', **options)
  expect_rejected(reason) { task.run }
  rejections += 1
end
task.instance_variable_set(:@verified_fixture_init, nil)
expect_rejected('no verified generation') { task.run }
rejections += 1
raise 'rejection reached handoff' unless $handoffs == 30 && $teardowns == 30 && $moves.empty?
puts({passed: true, iterations: $handoffs, rejections: rejections, privileged_actions: false}.to_json)
