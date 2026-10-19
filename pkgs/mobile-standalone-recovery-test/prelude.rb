# Doubles forbid real mounts, device opens, LVM activation and process execution.
STAGE = 1
LOADER = "/loader"
$events = []
$config = {}
module Configuration
  def self.[](key); $config[key]; end
end
class ProbeLogger
  def debug(_message); end
end
$logger = ProbeLogger.new
class Task
  def add_dependency(*args); $events << [:dependency, *args]; end
end
class SingletonTask < Task; end
module Tasks; end
module Dependencies
  class BaseDependency; end
end
module Targets
  def self.[](_name); Task.new; end
end
class Tasks::AutoResize < Task
  def initialize(*args, **options); $events << [:resize, args, options]; end
end
class Tasks::Luks < Task
  def initialize(*args); $events << [:luks, args]; end
end
class Tasks::Splash
  def self.instance; new; end
  def quit(reason); $events << [:splash_quit, reason]; end
end
module FileUtils
  def self.mkdir_p(path); $events << [:mkdir, path]; end
end
class MenuStopped < Exception; end
module System
  def self.which(*_args); raise "unexpected LVM lookup"; end
  def self.run(*args)
    raise "unexpected process: #{args}" unless args == [LOADER, "/applets/boot-selection.mrb"]
    $events << [:menu]
    raise MenuStopped if $events.count { |event| event == [:menu] } == 2
  end
  def self.exec(*_args); raise "unexpected stage-2 execution"; end
end
