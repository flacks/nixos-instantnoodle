# Run with the actual Mobile script loader. These doubles prohibit all real
# files, sleeps and reboot operations while exercising the production method.
module Tasks; end
class SingletonTask; end
STAGE = 1
load ARGV.shift
load ARGV.shift

class RebootObserved < Exception; end
module Process
  def self.pid; $test_pid; end
  def self.clock_gettime(_clock); $test_clock; end
end
class File
  def self.exist?(path); $test_exists.include?(path); end
  def self.write(path, contents)
    if path == '/proc/sysrq-trigger'
      raise 'unexpected emergency command' unless contents == 'b'
      $test_events << ['emergency_reset', $test_clock]
      raise RebootObserved unless $test_emergency_returns
      return
    end
    if path == '/run/mobile-physical-emergency-return'
      raise 'unexpected emergency marker' unless contents == "test-boot\n"
      $test_events << ['emergency_marker', $test_clock]
      return
    end
    raise 'receipt unavailable' if $test_receipt_failure
    raise 'unexpected write' unless path == '/run/mobile-physical-rejected.json'
    $test_receipt = JSON.parse(contents)
    $test_events << ['receipt', $test_clock]
  end
end
module System
  def self.spawn(*args)
    raise 'unexpected command' unless args == ['/mobile-physical-busybox', 'reboot', '-f']
    $test_events << ['reboot', $test_clock]
    raise 'exec failed' if $test_reboot == :failure
    raise RebootObserved if $test_reboot == :success
    123
  end
end
class Tasks::PhysicalRootFixture
  def sleep(seconds); $test_clock += seconds; end
  def log(message); $test_events << ['log', message]; end
end

def check(condition)
  raise 'assertion failed' unless condition
end
def reset
  $test_pid = 1
  $test_clock = 0.0
  $test_exists = ['/proc/sysrq-trigger']
  $test_receipt_failure = false
  $test_reboot = :success
  $test_events = []
  $test_receipt = nil
  $test_emergency_returns = false
end
def invoke(verified, task)
  Tasks::PhysicalRootFixture.allocate.recover_rejected(verified, 'test-boot', {'avb' => true}, task, 'rejected')
end
count = 0
[false, nil].each do |verified|
  reset
  begin
    invoke(verified, Object.new)
    raise 'recovery accepted without verified normal boot'
  rescue RuntimeError => error
    check(error.to_s == 'unverified rejection recovery' && $test_events.empty?)
  end
  count += 1
end
reset
$test_pid = 42
begin
  invoke(true, Object.new)
  raise 'recovery accepted outside physical PID 1'
rescue RuntimeError => error
  check(error.to_s == 'unverified rejection recovery' && $test_events.empty?)
end
count += 1
reset
$test_exists = []
begin
  invoke(true, Object.new)
  raise 'unavailable emergency interface accepted'
rescue RuntimeError => error
  check(error.to_s == 'emergency recovery unavailable' && $test_events.empty?)
end
count += 1

[:success, :failure, :stalled].each do |behavior|
  reset
  $test_reboot = behavior
  begin
    invoke(true, Object.new)
    raise 'rejection returned to task graph'
  rescue RebootObserved
    check($test_receipt['automatic_recovery'] && !$test_receipt['handoff_armed'])
    check($test_receipt['emergency_recovery'] == 'sysrq-b')
    check(!$test_receipt['generation_selected'] && !$test_receipt['mapper_created'])
    check($test_events.include?(['reboot', 5.0]))
    if behavior == :success
      check(!$test_events.any? { |e| e[0] == 'emergency_reset' })
    else
      check($test_events.any? { |e| e[0] == 'emergency_marker' && e[1] >= 35 && e[1] < 35.2 })
      check($test_events.last[0] == 'emergency_reset' && $test_clock >= 36 && $test_clock < 36.2)
    end
  end
  count += 1
end
reset
$test_receipt_failure = true
begin
  invoke(true, Object.new)
  raise 'receipt failure suppressed recovery'
rescue RebootObserved
  check($test_receipt == nil && $test_events.last == ['reboot', 5.0])
end
count += 1
reset
$test_exists = ['/proc/sysrq-trigger', '/dev/mapper/mobile-root-fixture', '/run/mobile-physical-media']
task = Object.new
task.instance_variable_set(:@verified_fixture_init, '/nix/store/test/init')
begin
  invoke(true, task)
  raise 'late verification failure returned to task graph'
rescue RebootObserved
  check($test_receipt['generation_selected'] && $test_receipt['mapper_created'] && $test_receipt['old_root_moved'])
  check(!$test_receipt['handoff_armed'])
end
count += 1
reset
$test_reboot = :stalled
$test_emergency_returns = true
begin
  invoke(true, Object.new)
  raise 'failed emergency reset returned to task graph'
rescue RuntimeError => error
  check(error.to_s == 'emergency reset returned')
end
count += 1
puts({passed: true, tests: count, actual_reboots: false, actual_file_writes: false}.to_json)
