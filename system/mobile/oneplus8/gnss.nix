{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.gnss;
in
{
  # Keep per-device rollout explicit; development qualification precedes
  # promotion to the stable phone.
  options.mobile.oneplus8.gnss = {
    enable = lib.mkEnableOption "OnePlus 8 GNSS through ModemManager and Phosh";
    wifiPositioning = lib.mkEnableOption ''
      Wi-Fi positioning in GeoClue, using beaconDB. Only observed network
      identifiers are sent; no data is submitted back.
    '';
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = !cfg.wifiPositioning || config.networking.networkmanager.enable;
        message = "GeoClue Wi-Fi positioning needs NetworkManager to provide scans.";
      }
    ];
    services.geoclue2 = {
      enable = true;
      # Upstream skips per-app authorization for native clients. Ask Phosh;
      # their self-reported desktop IDs still do not provide app isolation.
      package = pkgs.callPackage ../../../pkgs/geoclue-native-consent { };
      enableDemoAgent = false;
      whitelistedAgents = [ "sm.puri.Phosh" ];

      enableModemGPS = true;
      enableNmea = false;
      enable3G = false;
      enableCDMA = false;
      enableWifi = cfg.wifiPositioning;
      geoProviderUrl = "https://api.beacondb.net/v1/geolocate";
      submitData = false;
      enableStatic = false;

      # Let Phosh ask for each application's permission. Do not inherit the
      # module's browser exceptions or the diagnostic root-client allowlist.
      appConfig = lib.mkForce {
        # The Waydroid bridge is a system component; Android apps still
        # enforce their own location permissions.
        "org.mobilelinux.waydroid-location" = {
          isSystem = true;
          isAllowed = true;
        };
      };
    };

    systemd.services.geoclue.serviceConfig = {
      # GeoClue 2.7 also instantiates GeoIP when Wi-Fi positioning is
      # disabled. Keep that fallback isolated so satellite positioning does
      # not depend on the network. Wi-Fi mode needs the network namespace.
      PrivateNetwork = !cfg.wifiPositioning;
      LimitCORE = 0;
    };

    # Keep unresolved AFW restoration intent across daemon and object loss.
    # The journal contains only an opaque device binding and an operation nonce.
    systemd.services.ModemManager.serviceConfig = {
      StateDirectory = "ModemManager/gnss";
      StateDirectoryMode = "0700";
      # Main-process exit precedes final cgroup cleanup with KillMode=mixed.
      # The helper uses direct QRTR, never the possibly shared qmi-proxy.
      # Its own hard deadline is 60 seconds, leaving time for systemd cleanup.
      ExecStopPost = [ "${config.networking.modemmanager.package}/lib/ModemManager/mm-gnss-restore" ];
      TimeoutStopSec = 75;
      LimitCORE = 0;
    };
  };
}
