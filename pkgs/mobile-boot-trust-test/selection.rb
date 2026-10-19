# Experimental selection guard for an already verified fixture mount. This is
# attached to a separate SwitchRoot object, never to the live boot task. A real
# integration still needs an authenticated executable closure and root layout.
module VerifiedFixtureSelection
  class Rejected < StandardError; end

  def verified_fixture(init, stage: 1, cmdline: [], recovery: false)
    raise Rejected, "invalid generation" unless init.is_a?(String) &&
      init.match(%r{\A/nix/store/[a-z0-9]{32}-[a-z0-9._-]+/init\z}) && !init.include?("..")
    @verified_fixture_init = init
    @verified_fixture_stage = stage
    @verified_fixture_cmdline = cmdline
    @verified_fixture_recovery = recovery
    self
  end

  def check_verified_fixture
    raise Rejected, "no verified generation" unless @verified_fixture_init
    raise Rejected, "stage-0 is not qualified" unless @verified_fixture_stage == 1
    raise Rejected, "recovery is not qualified" if @verified_fixture_recovery
    init_params = @verified_fixture_cmdline.grep(/^init=/)
    raise Rejected, "init override" unless init_params.empty? || init_params == ["init=/init"]
    raise Rejected, "generation override" if @verified_fixture_cmdline.any? { |p|
      p == "mobile-nixos.generation" || p.start_with?("mobile-nixos.generation=")
    }
    raise Rejected, "kexec is not qualified" if @verified_fixture_cmdline.any? { |p|
      p == "mobile-nixos.kexec" || p.start_with?("mobile-nixos.kexec=")
    }
  end

  def default_selection_path
    check_verified_fixture
    File.dirname(@verified_fixture_init)
  end

  def selected_generation
    # Do not reuse the base class's potentially unverified cached selection.
    Tasks::SwitchRoot::NixOSGeneration.new(default_selection_path)
  end

  def will_kexec?
    check_verified_fixture
    false
  end

  def generate_selection
    raise Rejected, "writable generation discovery is disabled"
  end

  def choose_generation
    raise Rejected, "recovery selection is disabled"
  end

  def kexec_in_generation(_generation)
    raise Rejected, "kexec is not qualified"
  end

  def generation_file(_name, missing_allowed: false)
    raise Rejected, "generation execution is not qualified"
  end

  def run
    # A successful marker read must never turn this prototype into an unlock
    # or an executable handoff, even if invoked outside its fixture harness.
    raise Rejected, "fixture selection only; switch_root is not qualified"
  end
end
