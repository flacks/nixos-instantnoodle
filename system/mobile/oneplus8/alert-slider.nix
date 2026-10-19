{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.alertSlider;
  kernel = config.mobile.boot.stage-1.kernel.package;
  slider = import ../../../pkgs/oneplus8-alert-slider {
    inherit kernel lib;
    qcomteeProbe = import ../../../pkgs/qcomtee-probe-module { inherit kernel lib; };
  };
in
{
  options.mobile.oneplus8.alertSlider.enable =
    lib.mkEnableOption "OnePlus 8 IST8801 slider sound profiles";

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = config.mobile.oneplus8.haptics.enable;
        message = "The OnePlus 8 alert slider requires the shared haptics device tree.";
      }
      {
        assertion = config.boot.kernelPackages.kernel == kernel;
        message = "The OnePlus 8 alert slider requires the booted Mobile NixOS kernel.";
      }
    ];

    boot.extraModulePackages = [ slider ];
    boot.kernelModules = [ "oneplus8_alert_slider" ];
    services.udev.packages = [ slider ];
    system.build.oneplus8AlertSliderModule = slider;

    # feedbackd already knows the standard ABS_SND_PROFILE values and reads
    # the axis on startup. Retry until the kernel input device is available.
    systemd.user.services.fbd-alert-slider = {
      description = "Apply the OnePlus 8 alert slider feedback profile";
      wantedBy = [ "graphical-session.target" ];
      partOf = [ "graphical-session.target" ];
      serviceConfig = {
        ExecStart = "${pkgs.feedbackd}/libexec/fbd-alert-slider";
        Restart = "always";
        RestartSec = "3s";
      };
    };
  };
}
