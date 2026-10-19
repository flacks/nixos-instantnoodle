{ config, lib, pkgs, ... }:

{
  # Keep per-device rollout explicit; development qualification precedes
  # promotion to the stable phone.
  options.mobile.oneplus8.gnss.enable =
    lib.mkEnableOption "OnePlus 8 GNSS through ModemManager and Phosh";

  config = lib.mkIf config.mobile.oneplus8.gnss.enable {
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
      enableWifi = false;
      enableStatic = false;
      submitData = false;

      # Let Phosh ask for each application's permission. Do not inherit the
      # module's browser exceptions or the diagnostic root-client allowlist.
      appConfig = lib.mkForce { };
    };

    systemd.services.geoclue.serviceConfig = {
      # GeoClue 2.7 also instantiates GeoIP when Wi-Fi positioning is disabled.
      # The system bus remains reachable; GPS must work without that fallback.
      PrivateNetwork = true;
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
