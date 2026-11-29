class Tasks::OnePlus8NetworkRootfs < SingletonTask
  def initialize()
    add_dependency(:Target, :Environment)
    add_dependency(:Target, :Networking)
    add_dependency(:Mount, "/proc")
    add_dependency(:Mount, "/sys")
    add_dependency(:Mount, "/dev")
    add_dependency(:Mount, "/run")
    Targets[:SwitchRoot].add_dependency(:Task, self)
  end

  def run()
    System.run("sh", "/oneplus8-network-rootfs.sh")
  end

  def ux_priority()
    -20000
  end
end
