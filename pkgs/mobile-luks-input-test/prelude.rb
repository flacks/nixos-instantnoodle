MODE = ARGV.shift
SECRET = STDIN.read
class Task; end
module Tasks; end
module FileUtils
  def self.mkdir_p(path)
    raise "unexpected directory" unless path == "/run/cryptsetup"
  end
end
class TestLogger
  def debug(message); puts "LOG #{message}"; end
  def warn(message); puts "LOG #{message}"; end
end
$logger = TestLogger.new

class TestMessages
  def send(message); end
end
class TestReplies
  def initialize(values); @values = values; end
  def recv(*args)
    raise Errno::EWOULDBLOCK if @values.empty?
    value = @values.shift
    return value["raw"] if value.is_a?(Hash)
    {type: "reply", identifier: Progress[:command][:identifier], value: value}.to_json
  end
end
