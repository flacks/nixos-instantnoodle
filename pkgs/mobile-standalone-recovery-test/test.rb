def check(value, message)
  raise message unless value
end

root = {"device" => "/dev/definitely-missing-root", "label" => nil,
        "fsType" => "ext4", "options" => ["rw"], "depends" => [], "autoResize" => true}
luks = {"private" => {"device" => "/dev/definitely-missing-encrypted-data"}}

# Even stale/generated mount and LUKS entries cannot block standalone recovery.
$config = {"standaloneRecovery" => true, "bootFileSystems" => {"/" => root}, "luksDevices" => luks}
Mounting.create_boot_mount_points
check($events.empty?, "standalone recovery scheduled storage operations")
Tasks::Mount.allocate.refresh_lvm
check($events.empty?, "standalone recovery touched LVM")

# Normal boot still schedules its root, resize, and configured unlock tasks.
$config["standaloneRecovery"] = false
Mounting.create_boot_mount_points
check(Tasks::Mount.registry["/mnt"].source == root["device"], "normal root mount disappeared")
check($events.count { |event| event[0] == :resize } == 1, "normal resize task disappeared")
check($events.count { |event| event[0] == :luks } == 1, "normal LUKS task disappeared")

# Exercise the actual SwitchRoot method with a menu that returns once. It must
# restart the menu, never inspect the installed generation or switch root.
$config["standaloneRecovery"] = true
$events = []
class File
  def self.write(path, value)
    raise "unexpected persistent write" unless path == "/run/boot/standalone-recovery" && value == "ready\n"
    $events << [:ready]
  end
end
task = Tasks::SwitchRoot.allocate
def task.selected_generation; raise "unexpected generation selection"; end
def task.sleep(seconds)
  raise "unexpected wait" unless seconds == 1
  $events << [:wait]
end
begin
  task.run
  raise "standalone recovery returned to init"
rescue MenuStopped
end
check($events.count { |event| event == [:menu] } == 2, "menu was not restarted")
check($events.count { |event| event == [:ready] } == 1, "ready marker missing")
check($events.count { |event| event == [:wait] } == 1, "menu restart is not paced")
puts({passed: true, checks: 8, privileged_actions: false}.to_json)
