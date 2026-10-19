# Loading the opt-in module does not issue a Keymaster request. The client
# checks firmware/boot state and performs release only when its LUKS task runs.
class Tasks::OnePlus8KeyRelease < SingletonTask
  def initialize
    @needed = false
    return if Configuration["standaloneRecovery"]

    names = Configuration["oneplus8KeyReleaseMappings"] || []
    names.each do |name|
      task = (Tasks::Luks.registry || {})[name]
      raise "Missing configured OnePlus 8 LUKS task" unless task
      task.add_dependency(:Task, self)
    end
    @needed = !names.empty?
    add_dependency(:Task, Tasks::UDev.instance)
    add_dependency(:Target, :Environment)
    add_dependency(:Mount, "/proc")
    add_dependency(:Mount, "/sys")
  end

  def run
    return unless @needed
    return if File.exist?("/dev/qcom-keymaster-release")

    System.run("insmod", "/etc/oneplus8-key-release.ko", "development_only=1")
  rescue System::CommandError
    # The LUKS task owns fallback policy; an unavailable provider must not make
    # its explicitly configured recovery passphrase unreachable.
    $logger.warn("OnePlus 8 key-release module unavailable; LUKS recovery policy applies.")
  end
end
