# Only compiled into the disposable executable fixture, never the live task.
class Tasks::SwitchRoot
  alias disposable_original_run run
  def log(_message); end
end

module FileUtils
  def self.mkdir_p(path)
    # All four target directories must already be in the immutable image.
    raise "missing signed mountpoint" unless Dir.exist?(path)
  end
end

class Tasks::UDev
  def self.instance; new; end
  def teardown
    # The guest has fresh dummy /dev and no udev daemon; host udev is untouched.
    raise "not a disposable guest" unless File.read('/old-root-only') == "disposable\n"
  end
end

module System
  def self.which(name)
    raise "unexpected executable" unless name == "switch_root"
    ENV['PATH'] + '/switch_root'
  end
  def self.run(*args)
    raise "unexpected command" unless args.length == 4 && args[0, 2] == ['mount', '--move'] &&
      ['/proc', '/sys', '/dev', '/run'].include?(args[2]) && args[3] == '/mnt' + args[2]
    raise "mount move failed" unless Kernel.system(*args)
  end
  def self.exec(env, tool, root, init)
    raise "unexpected handoff" unless env == {} && tool == which('switch_root') && root == '/mnt'
    # The initrd's relocated library path must not survive into the generation.
    expected = ENV['MOBILE_FIXTURE_ROOT_DEVICE']
    path = ENV['PATH']
    ENV.keys.each { |key| ENV.delete(key) }
    ENV['MOBILE_FIXTURE_ROOT_DEVICE'] = expected
    ENV['PATH'] = path
    Kernel.exec(tool, root, init)
  end
end

raise "disposable PID 1 required" unless Process.pid == 1
raise "fixture arguments" unless ARGV.length == 1
object = Tasks::SwitchRoot.allocate
object.extend(VerifiedFixtureSelection)
object.verified_fixture(ARGV[0])
object.check_verified_fixture
raise "executable root check rejected" unless Kernel.system('exec-proof', 'before', ARGV[0])
# This narrowly scoped alias invokes the pinned, unmodified Mobile SwitchRoot
# run method. The regular selector's `run` remains an unconditional rejection.
object.disposable_original_run
raise "switch_root returned"
