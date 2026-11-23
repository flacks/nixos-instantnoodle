{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.mobile.androidApps.location;
  bridge = pkgs.writeShellApplication {
    name = "waydroid-location";
    runtimeInputs = [ (pkgs.python3.withPackages (p: [ p.dbus-next ])) ];
    text = ''
      exec ${pkgs.python3}/bin/python3 ${./waydroid-location.py} "$@"
    '';
  };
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
    systemd.services.waydroid-location = {
      description = "Forward GeoClue positions to the Waydroid GNSS socket";
      wantedBy = [ "waydroid-container.service" ];
      after = [
        "waydroid-container.service"
        "geoclue.service"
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
    users.groups.waydroid-gps = {
      gid = 1021;
    };
  };
}
