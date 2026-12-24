{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.mobile.androidApps.location;
  phosh = config.services.xserver.desktopManager.phosh;
  hal = pkgs.callPackage ../../pkgs/waydroid-gnss-hal { };
  python = pkgs.python3.withPackages (p: [
    p.dbus-next
    p.pygobject3
  ]);
  desktop = pkgs.makeDesktopItem {
    name = "org.mobilelinux.waydroid-location";
    desktopName = "Waydroid Location";
    comment = "Share the desktop location with Android applications";
    exec = "${bridge}/bin/waydroid-location --socket /run/waydroid-gnss/nmea.sock";
    noDisplay = true;
    extraConfig = {
      "X-Geoclue-Reason" = "Android applications use location through Waydroid.";
    };
  };
  bridge = pkgs.writeShellApplication {
    name = "waydroid-location";
    runtimeInputs = [
      python
      pkgs.dconf
    ];
    text = ''
      export XDG_RUNTIME_DIR="''${XDG_RUNTIME_DIR:-/run/user/$UID}"
      export GI_TYPELIB_PATH=${pkgs.glib}/lib/girepository-1.0
      export GIO_EXTRA_MODULES=${pkgs.dconf.lib}/lib/gio/modules
      export GSETTINGS_SCHEMA_DIR=${pkgs.gsettings-desktop-schemas}/share/gsettings-schemas/gsettings-desktop-schemas-${pkgs.gsettings-desktop-schemas.version}/glib-2.0/schemas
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
        Seconds between GeoClue client renewals. The Android socket stays
        connected while the bridge replaces a stalled or expired client.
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

    mobile.androidApps.extraPatches = [ ./waydroid-gnss.patch ];
    users.groups.waydroid-gps = {
      gid = 1021;
    };
    systemd.tmpfiles.rules = [
      "d /run/waydroid-gnss 0755 ${phosh.user} waydroid-gps -"
    ];
    # waydroid-restart clears a tracked session that blocks a relaunch.
    environment.systemPackages = [
      desktop
      (pkgs.writeShellApplication {
        name = "waydroid-restart";
        runtimeInputs = [
          pkgs.systemd
          pkgs.procps
          pkgs.waydroid
          pkgs.sudo
          pkgs.util-linux
        ];
        text = builtins.readFile ./waydroid-restart.sh;
      })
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
        User = phosh.user;
        SupplementaryGroups = [ "waydroid-gps" ];
        Restart = "always";
        RestartSec = 2;
        TimeoutStopSec = 30;
        NoNewPrivileges = true;
        UMask = "0077";
      };
    };

    # The container mounts only the socket directory; the socket is readable
    # by Android's gps group and apps use LocationManager permissions.
    systemd.services.waydroid-container = {
      requires = [ "waydroid-gnss-prepare.service" ];
      after = [ "waydroid-gnss-prepare.service" ];
    };
    system.build.oneplus8WaydroidGnssHal = hal;

  };
}
