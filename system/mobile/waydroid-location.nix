{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.mobile.androidApps.location;
  hal = pkgs.callPackage ../../pkgs/waydroid-gnss-hal { };
  python = pkgs.python3.withPackages (p: [ p.dbus-next ]);
  bridge = pkgs.writeShellApplication {
    name = "waydroid-location";
    runtimeInputs = [ python ];
    text = ''
      exec ${python}/bin/python3 ${./waydroid-location.py} "$@"
    '';
  };
  overlay = "${pkgs.python3}/bin/python3 ${./waydroid-gnss-overlay.py}";
in
{
  options.mobile.androidApps.location = {
    enable = lib.mkEnableOption ''
      forwarding GeoClue positions to Waydroid through the host NMEA socket
    '';
    timeout = lib.mkOption {
      type = lib.types.ints.positive;
      default = 600;
      description = ''
        How long the GeoClue client waits for a position before exiting.
        Android restarts the client when it still wants location.
      '';
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = config.mobile.androidApps.enable;
        message = "Waydroid location requires mobile.androidApps.enable.";
      }
      {
        assertion = config.mobile.oneplus8.gnss.enable;
        message = "Waydroid location requires the OnePlus 8 GNSS and GeoClue stack.";
      }
      {
        assertion = config.services.geoclue2.enable;
        message = "Waydroid location requires GeoClue to be enabled.";
      }
    ];

    systemd.tmpfiles.rules = [
      "d /run/waydroid-gnss 0755 root root -"
    ];
    systemd.services.waydroid-gnss-prepare = {
      description = "Stage the Waydroid GNSS HAL";
      before = [ "waydroid-container.service" ];
      partOf = [ "waydroid-container.service" ];
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        ExecStart = "${overlay} --package ${hal}";
        ExecStop = "${overlay} --disable";
      };
    };
    systemd.services.waydroid-location = {
      description = "Forward GeoClue positions to the Waydroid GNSS socket";
      wantedBy = [ "waydroid-container.service" ];
      after = [
        "waydroid-container.service"
        "geoclue.service"
        "waydroid-gnss-prepare.service"
      ];
      bindsTo = [ "waydroid-container.service" ];
      partOf = [ "waydroid-container.service" ];
      unitConfig.StartLimitIntervalSec = 0;
      serviceConfig = {
        ExecStart = "${bridge}/bin/waydroid-location --socket /run/waydroid-gnss/nmea.sock --timeout ${toString cfg.timeout}";
        Restart = "always";
        RestartSec = 2;
        TimeoutStopSec = 30;
        NoNewPrivileges = true;
        UMask = "0077";
      };
    };

    # Bind only the socket directory into the container. The socket itself is
    # readable by Android's gps group; apps use LocationManager permissions.
    systemd.services.waydroid-container = {
      requires = [ "waydroid-gnss-prepare.service" ];
      after = [ "waydroid-gnss-prepare.service" ];
    };
    systemd.services.waydroid-container.serviceConfig = {
      SupplementaryGroups = [ "waydroid-gps" ];
    };
    users.groups.waydroid-gps = {
      gid = 1021;
    };
    system.build.oneplus8WaydroidGnssHal = hal;
  };
}
