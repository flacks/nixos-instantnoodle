{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.mobile.androidApps;
  phosh = config.services.xserver.desktopManager.phosh;
  program = pkgs.callPackage ../../pkgs/waydroid-mpris {
    waydroid = config.virtualisation.waydroid.package;
  };
in
{
  options.mobile.androidApps.mediaControls =
    lib.mkEnableOption "Waydroid media controls through MPRIS"
    // {
      default = true;
    };

  config = lib.mkIf (cfg.enable && cfg.mediaControls) {
    assertions = [
      {
        assertion = phosh.enable;
        message = "The Waydroid media bridge currently requires a Phosh desktop user.";
      }
    ];
    systemd.services.waydroid-mpris = {
      description = "Android media controls for the desktop session";
      wantedBy = [ "waydroid-container.service" ];
      after = [
        "waydroid-container.service"
        "phosh.service"
      ];
      bindsTo = [
        "waydroid-container.service"
        "phosh.service"
      ];
      partOf = [
        "waydroid-container.service"
        "phosh.service"
      ];
      unitConfig.StartLimitIntervalSec = 0;
      serviceConfig = {
        ExecStart = "${program.python}/bin/python3 ${program}/libexec/transport.py --user ${lib.escapeShellArg phosh.user} --dex ${program}/libexec/media.dex --android-env ${program}/libexec/android-env.json --lxc-attach ${pkgs.lxc}/bin/lxc-attach --publisher-python ${program.python}/bin/python3";
        Restart = "always";
        RestartSec = 5;
        TimeoutStopSec = 30;
        NoNewPrivileges = true;
        UMask = "0077";
      };
    };
  };
}
