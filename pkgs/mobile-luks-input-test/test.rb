initial_fds = Dir.glob("/proc/self/fd/*").length
Progress.instance_variable_set(:@messages_socket, TestMessages.new)
error = nil
begin
  case MODE
  when "provider"
    # Expanded into this lexical scope by the test-bytecode builder.
    __PROVIDER_TEST__
  when "input"
    System.run_with_input(SECRET, *ARGV)
  when "luks"
    Progress.instance_variable_set(:@replies_socket, TestReplies.new(["wrong-" + SECRET, SECRET]))
    task = Tasks::Luks.allocate
    task.instance_variable_set(:@source, ARGV.shift)
    task.instance_variable_set(:@mapper, "mobile-luks-input-fixture")
    # Real cryptsetup validates the LUKS key without creating a host mapping.
    task.instance_variable_set(:@cryptsetup_args, ["--test-passphrase"])
    task.run
    raise "ask command retained" if Progress[:command]
  when "binary-key"
    args = ["cryptsetup", "open", "--test-passphrase", "--key-file=-", ARGV.shift]
    rejected = false
    begin
      System.run_with_input("wrong-" + SECRET, *args)
    rescue System::CommandError
      rejected = true
    end
    raise "wrong binary key accepted" unless rejected
    System.run_with_input(SECRET, *args)
  when "reply"
    replies = TestReplies.new([{ "raw" => '{"value":"' + SECRET },
      { "raw" => '[]' }, nil, 17, SECRET])
    Progress.instance_variable_set(:@replies_socket, replies)
    raise "malformed reply accepted" unless Progress.read_reply.nil?
    value = Progress.ask("Fixture passphrase")
    raise "reply changed" unless value == SECRET
    raise "ask command retained" if Progress[:command]
  when "splash"
    Configuration = {}
    module Args
      def self.get(key, default); key == :verbose ? true : default; end
    end
    class BatteryDisplay
      def initialize(timeout); end
      def holding=(holding); end
      def tick; end
      def restore; end
    end
    class UI
      def fade_in(*args); end
      def set_progress(*args); end
      def show_recovery_notice(*args); end
      def set_label(*args); end
      def ask_user(placeholder:, identifier:, cb:); cb.call(SECRET); end
    end
    module ZMQ
      class Sub
        def initialize(*args); @sent = false; end
        def recv(*args)
          raise Errno::EWOULDBLOCK if @sent
          @sent = true
          {command: {name: "ask", identifier: "fixture", placeholder: "Passphrase"}}.to_json
        end
      end
      class Pub
        def initialize(*args); end
        def send(msg)
          raise "splash reply changed" unless JSON.parse(msg)["value"] == SECRET
        end
      end
    end
    module LVGUI
      REFRESH_RATE = 30
      def self.main_loop(refresh_rate:)
        yield
        puts 'RESULT {"passed":true,"splash":true}'
        exit 0
      end
    end
    load ARGV.shift
  else
    raise "unknown mode"
  end
rescue System::CommandError => exception
  error = exception.message
  puts "ERROR #{error}"
end
raise "descriptor leak" unless Dir.glob("/proc/self/fd/*").length == initial_fds
begin
  Process.wait(-1, Process::WNOHANG)
  raise "unreaped child"
rescue Errno::ECHILD
end
puts "RESULT #{ {passed: error.nil?, error: error, descriptors_closed: true, children_reaped: true}.to_json }"
