mode, receipt, python, helper, source = ARGV
raise "File::Stat block type unavailable" if File.stat("/dev/null").blockdev?
mapper = "mobile-luks-input-fixture"
fallback = ["failure-fallback", "missing-fallback"].include?(mode)
$provider_mode = mode
$provider_receipt = receipt
$provider_asks = 0
$provider_allow_ask = fallback

class Task
  attr_reader :dependencies
  def add_dependency(*args)
    @dependencies ||= []
    @dependencies << args
  end
end
class Tasks::UDev
  def self.instance; @instance ||= new; end
end
class Tasks::Splash
  def self.instance; @instance ||= new; end
end
module Configuration
  def self.[](key); $provider_configuration[key]; end
end
class ProviderFailure < StandardError; end
module System
  def self.failure(code, *args, **kwargs)
    raise "wrong failure code" unless code == "CRYPTSETUP_PROVIDER_FAILED"
    raise ProviderFailure
  end
end

# Model only the mapping boundary: the real helper runs and writes its receipt.
# Keep all executable/path checks and every other File operation real.
class << File
  alias_method :provider_real_exist?, :exist?
  alias_method :provider_real_stat, :stat
  def exist?(path)
    if path == "/dev/mapper/mobile-luks-input-fixture"
      $provider_mode != "success-empty" && provider_real_exist?($provider_receipt)
    else
      provider_real_exist?(path)
    end
  end
  def stat(path)
    if path == "/dev/mapper/mobile-luks-input-fixture"
      ProviderStat.new
    else
      provider_real_stat(path)
    end
  end
end
class ProviderStat
  def blockdev?; $provider_mode != "success-regular"; end
end
class << Progress
  alias_method :provider_real_ask, :ask
  def ask(prompt)
    raise "unexpected passphrase prompt" unless $provider_allow_ask
    $provider_asks += 1
    provider_real_ask(prompt)
  end
end

command = [python, helper, mode, receipt]
command = ["/no-such-unlock-provider"] if mode.start_with?("missing-")
command = [python + " with spaces"] if mode == "spaced-program"
$provider_configuration = {
  "luksUnlockProviders" => {
    mapper => {"command" => command, "mounts" => ["/metadata"]}
  }
}
info = {"fallbackToPassword" => fallback, "allowDiscards" => true, "bypassWorkqueues" => true}
task = Tasks::Luks.new(source, mapper, info)
raise "provider mount dependency missing" unless task.dependencies.include?([:Mount, "/metadata"])
raise "source dependency missing" unless task.dependencies.include?([:Devices, source])
if fallback
  task.instance_variable_set(:@cryptsetup_args, ["--test-passphrase"])
  Progress.instance_variable_set(:@replies_socket, TestReplies.new(["wrong-" + SECRET, SECRET]))
end
rejected = false
begin
  task.run
rescue ProviderFailure
  rejected = true
end
raise "wrong recovery prompt count" unless $provider_asks == (fallback ? 2 : 0)
if !mode.start_with?("missing-") && mode != "spaced-program"
  r = JSON.parse(File.read(receipt))
  raise "provider argv changed" unless r["source"] == source && r["mapper"] == mapper
  flags = fallback ? ["--test-passphrase"] : ["--allow-discards", "--perf-no_read_workqueue", "--perf-no_write_workqueue"]
  raise "provider flags changed" unless r["flags"] == flags
end
error = "provider rejected" if rejected
