{
  config,
  lib,
  pkgs,
  ...
}:

# The Phosh location quick setting and Phosh's GeoClue agent share one
# setting: org.gnome.system.location. Phosh refuses a client above the
# enabled max-accuracy-level, and the Waydroid bridge is a GeoClue client.
# GeoClue also rereads its Wi-Fi submission switches from conf.d on restart,
# which is how the runtime submission toggle takes effect.

let
  cfg = config.mobile.oneplus8.locationSettings;
  # Apply a dconf key in the live Phosh session when one is running.
  phoshUser = config.services.xserver.desktopManager.phosh.user;
  sessionEnv = ''
    uid=$(id -u)
    if [ -S "/run/user/''${uid}/bus" ]; then
      XDG_RUNTIME_DIR=/run/user/''${uid}
      DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/''${uid}/bus
      export XDG_RUNTIME_DIR DBUS_SESSION_BUS_ADDRESS
    fi
  '';
  # Write the GeoClue submission switch; the caller passes true or false.
  submitConf = ''
    write_submission() {
      printf '[wifi]\nsubmit-data=%s\nsubmission-url=${cfg.submissions.beaconDbUrl}\nsubmission-nick=geoclue\n' "$1" \
        > /run/geoclue-submission/90-wifi-submit.conf
    }
  '';
  # The location schema ships in gsettings-desktop-schemas' gsettings-schemas
  # tree, which is not on the default data path of a non-desktop session.
  schemaPath =
    "${pkgs.gsettings-desktop-schemas}/share/gsettings-schemas/gsettings-desktop-schemas-${pkgs.gsettings-desktop-schemas.version}";
in
{
  options.mobile.oneplus8.locationSettings = {
    enable = lib.mkEnableOption "runtime location and Wi-Fi submission toggles";

    submissions = {
      enable = lib.mkOption {
        type = lib.types.bool;
        default = false;
        description = ''
          Start with Wi-Fi network submission to beaconDB enabled. The
          submission toggle in the quick setting changes it until reboot.
        '';
      };
      beaconDbUrl = lib.mkOption {
        type = lib.types.str;
        default = "https://api.beacondb.net/v2/geosubmit";
        description = "Ichnaea-compatible submission endpoint.";
      };
    };
  };

  config = lib.mkIf cfg.enable {
    # Runtime state lives in this tmpfs so the configured default wins again
    # after a reboot, while the quick setting can change it immediately.
    systemd.tmpfiles.rules = [
      "d /run/geoclue-submission 0755 ${phoshUser} users -"
    ];
    # The submission switch takes effect when GeoClue rereads conf.d. Allow
    # only the desktop user to restart that unit, without a broad polkit grant.
    security.polkit.extraConfig = ''
      polkit.addRule(function(action, subject) {
        if (action.id == "org.freedesktop.systemd1.manage-units" &&
            action.lookup("unit") == "geoclue.service" &&
            (action.lookup("verb") == "restart" || action.lookup("verb") == "try-restart") &&
            subject.user == "${phoshUser}" &&
            subject.local && subject.active) {
          return polkit.Result.YES;
        }
      });

      // waydroid-restart manages the container: let the desktop user stop and
      // start that unit without a password prompt, nothing else.
      polkit.addRule(function(action, subject) {
        if (action.id == "org.freedesktop.systemd1.manage-units" &&
            (action.lookup("unit") == "waydroid-container.service" ||
             action.lookup("unit") == "waydroid-sensord.service") &&
            (action.lookup("verb") == "start" || action.lookup("verb") == "stop" ||
             action.lookup("verb") == "restart") &&
            subject.user == "${phoshUser}" &&
            subject.local && subject.active) {
          return polkit.Result.YES;
        }
      });

      // The sensor proxy refcounts claimants, so the desktop user, the
      // GeoClue daemon (compass source) and the Waydroid bridge can hold the
      // compass at once. Only the claim action is granted, not other sensors.
      polkit.addRule(function(action, subject) {
        if (action.id == "net.hadess.SensorProxy.claim-sensor" &&
            (subject.user == "${phoshUser}" || subject.user == "geoclue")) {
          return polkit.Result.YES;
        }
      });
    '';

    systemd.services.geoclue-submission-default = {
      description = "Write the default Wi-Fi submission switch";
      before = [ "geoclue.service" ];
      partOf = [ "geoclue.service" ];
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
      };
      script = ''
        ${submitConf}
        # A restart of geoclue also restarts this unit; keep a runtime choice.
        if [ ! -e /run/geoclue-submission/90-wifi-submit.conf ]; then
          write_submission ${if cfg.submissions.enable then "true" else "false"}
          chown ${phoshUser} /run/geoclue-submission/90-wifi-submit.conf
        fi
      '';
    };

    # conf.d entries load after /etc/geoclue/geoclue.conf, so this overrides
    # both the static file and the module's submit-data setting.
    environment.etc."geoclue/conf.d/90-wifi-submit.conf".source =
      "/run/geoclue-submission/90-wifi-submit.conf";
    systemd.services.geoclue = {
      wants = [ "geoclue-submission-default.service" ];
      after = [ "geoclue-submission-default.service" ];
    };

    # Inspect or change the switches from a shell:
    #   waydroid-location-toggle status
    #   waydroid-location-toggle submission on|off
    #   waydroid-location-toggle location on|off
    environment.systemPackages = [
      (pkgs.writeShellApplication {
        name = "waydroid-location-toggle";
        runtimeInputs = [ pkgs.dconf pkgs.systemd pkgs.gnugrep ];
        text = ''
          ${sessionEnv}
          export GSETTINGS_SCHEMA_DIR=${schemaPath}
          ${submitConf}

          submission() {
            case "''${1:-}" in
              on|off) write_submission "$([ "$1" = on ] && echo true || echo false)"
                      systemctl try-restart geoclue.service ;;
              *) echo "usage: $0 submission on|off" >&2; return 2 ;;
            esac
          }

          location() {
            case "''${1:-}" in
              on|off) dconf write /org/gnome/system/location/enabled \
                        "$([ "$1" = on ] && echo true || echo false)" ;;
              *) echo "usage: $0 location on|off" >&2; return 2 ;;
            esac
          }

          status() {
            printf 'location=%s\n' "$(dconf read /org/gnome/system/location/enabled)"
            printf 'max-accuracy-level=%s\n' "$(dconf read /org/gnome/system/location/max-accuracy-level)"
            grep -E '^submit-data=' /run/geoclue-submission/90-wifi-submit.conf
          }

          case "''${1:-status}" in
            status) status ;;
            submission) shift; submission "$@" ;;
            location) shift; location "$@" ;;
            *) echo "usage: $0 [status|submission on|off|location on|off]" >&2; exit 2 ;;
          esac
        '';
      })
    ];

    # The upstream quick setting only flips the GSettings key. Phosh's GeoClue
    # agent enforces it for new clients, and the bridge stops writing NMEA
    # while it is off, so Android loses its fix instead of keeping a stale one.
    programs.dconf.profiles.user.databases = [
      {
        settings."sm/puri/phosh/plugins".quick-settings = [
          "wifi-hotspot-quick-setting"
          "mobile-data-quick-setting"
          "power-profile-quick-setting"
          "location-quick-setting"
        ];
      }
    ];

    assertions = [
      {
        assertion = config.services.geoclue2.enable;
        message = "Runtime location toggles require GeoClue.";
      }
    ];
  };
}
