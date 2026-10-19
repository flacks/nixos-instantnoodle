# Finish the one-time kernel RTC clock initialization before systemd restores
# its persistent clock. Do not write the shared Android RTC or its offset.
class Tasks::OnePlus8Rtc < SingletonTask
  def initialize
    return if Configuration["standaloneRecovery"]

    Targets[:SwitchRoot].add_dependency(:Task, self)
    add_dependency(:Task, Tasks::UDev.instance)
    add_dependency(:Target, :Environment)
    add_dependency(:Mount, "/proc")
    add_dependency(:Mount, "/sys")
  end

  def run
    return if Configuration["standaloneRecovery"]

    System.run("modprobe", "rtc-pm8xxx")
    unless File.exist?("/sys/class/rtc/rtc0/name")
      raise "OnePlus 8 RTC did not register before stage-2 clock restoration"
    end

    log("OnePlus 8 RTC registered before stage-2 clock restoration")
  end
end
