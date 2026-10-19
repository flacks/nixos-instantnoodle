# Run only in a private mount namespace with a fresh tmpfs /dev.
raise 'private mount namespace required' unless File.readlink('/proc/self/ns/mnt') != ENV['PARENT_MNT_NS']
raise 'fresh test /dev required' unless File.read('/dev/mobile-device-link-test') == "disposable\n"
raise 'unexpected preexisting fd link' if File.exist?('/dev/fd') || File.symlink?('/dev/fd')
module Tasks; end
class SingletonTask; end
load ARGV.shift
load ARGV.shift
raise 'unexpected arguments' unless ARGV.empty?
task = Tasks::PhysicalRootFixture.allocate
task.prepare_handoff_devices
task.prepare_handoff_devices
{'fd' => '/proc/self/fd', 'stdin' => '/proc/self/fd/0',
 'stdout' => '/proc/self/fd/1', 'stderr' => '/proc/self/fd/2'}.each do |name, target|
  raise 'wrong device link' unless File.readlink('/dev/' + name) == target
end
def rejected(task, expected)
  begin
    task.prepare_handoff_devices
  rescue => error
    raise 'wrong rejection' unless error.to_s == expected
    return
  end
  raise 'unsafe existing device accepted'
end
File.delete('/dev/fd')
File.open('/dev/fd', 'w') { |file| file.write('preserve') }
rejected(task, 'unexpected handoff device: /dev/fd')
raise 'existing file changed' unless File.read('/dev/fd') == 'preserve'
File.delete('/dev/fd')
File.symlink('/missing-test-target', '/dev/fd')
rejected(task, 'unexpected handoff device link: /dev/fd')
raise 'existing link changed' unless File.readlink('/dev/fd') == '/missing-test-target'
File.delete('/dev/fd')
task.prepare_handoff_devices
puts({passed: true, fresh_links: 4, idempotent: true, rejections: 2}.to_json)
