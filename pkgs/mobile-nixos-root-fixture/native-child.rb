# Disposable native namespace fixture. This is not installed in either phone.
class Tasks::SwitchRoot
  alias disposable_original_run run
  def log(_message); end
end

module FileUtils
  def self.mkdir_p(path)
    raise "missing verified mountpoint" unless Dir.exist?(path)
  end
end

class Tasks::UDev
  def self.instance; new; end
  def teardown
    # nspawn supplies /dev; there is no initrd udev daemon in this fixture.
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
    ENV.keys.each { |key| ENV.delete(key) }
    # Required by systemd's documented container interface. No initrd loader
    # paths or shell startup variables survive the handoff.
    ENV['container'] = 'systemd-nspawn'
    Kernel.exec(tool, root, init)
  end
end

begin
  raise "native PID 1 required" unless Process.pid == 1
  raise "fixture arguments" unless ARGV.length == 2
  # nspawn deliberately makes its payload mounts shared. MS_MOVE refuses a
  # source beneath a shared parent; this initrd fixture needs private mounts.
  raise "private mounts failed" unless Kernel.system('mount', '--make-rprivate', '/')
  init, variant = ARGV
  raise "fixture variant" unless ['good', 'shadow-store', 'wrong-device', 'generation', 'override', 'timeout'].include?(variant)
  if variant == 'timeout'
    puts 'MOBILE_SWITCHROOT_WAIT: disposable hang'
    Kernel.system('sleep', '30')
    raise "timeout not enforced"
  end
  object = Tasks::SwitchRoot.allocate
  object.extend(VerifiedFixtureSelection)
  object.verified_fixture(init, cmdline: variant == 'override' ? ['init=/untrusted'] : [])
  object.check_verified_fixture
  raise "generation mismatch" unless File.read('/mnt/mobile-root-generation') == init + "\n"
  if variant == 'shadow-store'
    raise "shadow setup failed" unless Kernel.system('mount', '-t', 'tmpfs', 'tmpfs', '/mnt/nix/store')
  end
  raise "executable root check rejected" unless Kernel.system('exec-proof', 'before', init)
  # The complete closure is checked before any writable mounts. Only these
  # explicitly named runtime directories may be added before SwitchRoot runs.
  ['etc', 'var', 'tmp', 'bin', 'usr', 'home', 'root', 'lib', 'srv', 'nix/var'].each do |part|
    raise "missing runtime directory" unless Dir.exist?('/mnt/' + part)
    raise "runtime mount failed" unless Kernel.system('mount', '-t', 'tmpfs',
      '-o', 'mode=0755,nosuid,nodev,size=128M', 'tmpfs', '/mnt/' + part)
  end
  raise "tmp permissions failed" unless Kernel.system('chmod', '1777', '/mnt/tmp')
  File.write('/run/mobile-native-handoff', "checked\n")
  puts 'MOBILE_SWITCHROOT_HANDOFF: checked'
  object.disposable_original_run
  raise "switch_root returned"
rescue => e
  puts 'MOBILE_SWITCHROOT_REJECT: ' + e.message
  exit 1
end
