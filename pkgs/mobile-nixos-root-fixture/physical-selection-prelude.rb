# Test doubles reject all real mount, UDev and exec operations.

STAGE = 1
PROBE_DIRECTORY = ARGV.shift
PROBE_SLEEP = ARGV.shift
raise "test arguments" unless PROBE_DIRECTORY && PROBE_SLEEP && ARGV.empty?
module Tasks; end
module Configuration
  def self.[](_key); nil; end
end
class SingletonTask
  include Singleton
  def add_dependency(*args); end
  def log(msg); end
end
class ProbeLogger
  def debug(_msg); end
  def fatal(msg); raise msg; end
end
$logger = ProbeLogger.new
class Tasks::ProgressSocket < SingletonTask; end
class Tasks::UDev < SingletonTask
  def teardown; $teardowns += 1; end
end
module System
  def self.run(*args)
    raise 'unexpected command' unless args[0..1] == ['mount', '--move']
    $moves << args[2..3]
  end
  def self.which(name)
    raise 'unexpected tool' unless name == 'switch_root'
    '/fixture/switch_root'
  end
  def self.exec(*args)
    expected = [{}, '/fixture/switch_root', '/mnt', '/nix/store/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-probe/init']
    raise 'unexpected handoff' unless args == expected
    $handoffs += 1
  end
end
module FileUtils
  def self.mkdir_p(path)
    raise 'unexpected mkdir' unless ['/mnt/proc','/mnt/sys','/mnt/dev','/mnt/run'].include?(path)
  end
end
