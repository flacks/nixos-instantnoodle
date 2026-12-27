{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.haptics;
  kernel = config.mobile.boot.stage-1.kernel.package;
  haptics = import ../../../pkgs/aw8697-haptics {
    inherit kernel lib;
    development = false;
    qcomteeProbe = import ../../../pkgs/qcomtee-probe-module { inherit kernel lib; };
  };
  feedbackTheme = pkgs.runCommand "oneplus8-feedback-theme" { } ''
    export GSETTINGS_BACKEND=memory
    export XDG_DATA_DIRS=${pkgs.feedbackd}/share
    ${pkgs.feedbackd}/bin/fbd-theme-validate ${./feedback.json}
    mkdir -p "$out/share/feedbackd/themes"
    cp ${./feedback.json} "$out/share/feedbackd/themes/oneplus,instantnoodle.json"
    ln -s oneplus,instantnoodle.json "$out/share/feedbackd/themes/oneplus,instantnoodlet.json"
  '';
  dtb =
    pkgs.runCommand "oneplus8-haptics.dtb"
      {
        nativeBuildInputs = [
          pkgs.python3
          pkgs.dtc
        ];
        PYTHONPATH = lib.concatStringsSep ":" [
          ../../../pkgs/aw8697-haptics
          ../../../pkgs/oneplus8-input-discovery
        ];
      }
      ''
        python3 -B ${../../../pkgs/aw8697-haptics/test_dtb.py}
        python3 -B ${../../../pkgs/aw8697-haptics/dtb.py} \
          ${kernel}/dtbs/qcom/sm8250-oneplus-instantnoodle.dtb "$out" ${lib.optionalString config.mobile.oneplus8.alertSlider.enable "--slider"}
      '';
in
{
  options.mobile.oneplus8.haptics = {
    enable = lib.mkEnableOption "OnePlus 8 AW8697 haptic feedback";
    strongerAlerts = lib.mkEnableOption ''
      experimental stronger incoming call and message vibrations above
      60% in Mobile Settings on the built-in AW8697
    '';
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = config.boot.kernelPackages.kernel == kernel;
        message = "OnePlus 8 haptics requires the same kernel for Mobile NixOS and stage-2 modules.";
      }
    ];

    # The common display module selects the unmodified kernel DTB at priority 50.
    # Apply the physically qualified GPIO 61 correction and real haptics node.
    mobile.system.android.bootimg.dtb = lib.mkOverride 40 dtb;
    boot.extraModulePackages = [ haptics ];
    boot.kernelModules = [ "aw8697_haptics" ];
    services.udev.packages = [ haptics ];
    # Tag only the onboard device. Keep the system libfeedback and existing
    # Phosh clients unchanged while testing the replacement daemon.
    services.udev.extraRules = lib.mkIf cfg.strongerAlerts ''
      SUBSYSTEM=="input", KERNEL=="event*", SUBSYSTEMS=="input", ATTRS{name}=="Awinic AW8697 haptics", ENV{ONEPLUS8_ALERT_GAIN}="1"
    '';
    programs.feedbackd.package = lib.mkIf cfg.strongerAlerts (
      pkgs.callPackage ../../../pkgs/feedbackd-instantnoodle { }
    );
    # The shared default remains adjustable in Mobile Settings.
    programs.dconf.profiles.user.databases = [
      { settings."org/sigxcpu/feedbackd".max-haptic-strength = 0.6; }
    ];
    # Distinct notification pulses use the standard user strength preference.
    # Keypress uses a short device-specific pulse; sounds and silent mode are inherited.
    environment.pathsToLink = [ "/share/feedbackd" ];
    environment.systemPackages = [ feedbackTheme ];
    system.build.oneplus8FeedbackTheme = feedbackTheme;
    system.build.oneplus8HapticsModule = haptics;
    system.build.oneplus8HapticsDtb = dtb;
  };
}
