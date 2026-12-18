{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.ims;
  package = pkgs.callPackage ../../../pkgs/81voltd {
    # Mobile NixOS's legacy QRTR utilities do not supply the library's modern
    # pkg-config interface. Keep that namespace daemon unchanged.
    qrtr = pkgs.callPackage "${pkgs.path}/pkgs/by-name/qr/qrtr/package.nix" { };
  };
in
{
  options.mobile.oneplus8.ims.enable = lib.mkEnableOption "modem-requested IMS data on OnePlus 8";

  config = lib.mkIf cfg.enable {
    systemd.services.oneplus8-ims = {
      description = "OnePlus 8 IMS data service";
      wantedBy = [
        "multi-user.target"
        "ModemManager.service"
      ];
      requires = [ "ModemManager.service" ];
      partOf = [ "ModemManager.service" ];
      after = [ "ModemManager.service" ];
      environment.QVD_STATE_DIRECTORY = "/run/oneplus8-ims";
      # The initial EPS profile update briefly reports registration during
      # radio power down. Announce IMSD after a stable registration so the
      # modem can issue its first request on the established connection.
      environment.QVD_WAIT_FOR_REGISTRATION = "1";
      # Graceful shutdown releases only bearers created by this process. A
      # crash preserves the marker and requires ownership inspection; blindly
      # restarting would strand a connected bearer and duplicate its owner.
      serviceConfig = {
        ExecStart = "${package}/bin/81voltd";
        Restart = "no";
        TimeoutStopSec = 95;
        RuntimeDirectory = "oneplus8-ims";
        RuntimeDirectoryMode = "0700";
        RuntimeDirectoryPreserve = true;
        UMask = "0077";
        LimitCORE = 0;
        NoNewPrivileges = true;
        ProtectSystem = "strict";
        ProtectHome = true;
      };
    };
    system.build.oneplus8IMSService = config.systemd.units."oneplus8-ims.service".unit;
  };
}
