{
  config,
  lib,
  pkgs,
  ...
}:

# The host half of Android sensor forwarding: publish the OnePlus 8's stock
# compass on a private socket that only the Waydroid container's HAL reads.

let
  cfg = config.mobile.oneplus8.androidSensors;
  daemon = pkgs.callPackage ../../../pkgs/waydroid-sensord { };
in
{
  options.mobile.oneplus8.androidSensors = {
    enable = lib.mkEnableOption "host sensors for Android applications in Waydroid";
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = config.mobile.androidApps.enable;
        message = "Android sensor forwarding requires mobile.androidApps.enable.";
      }
      {
        assertion = config.hardware.sensor.iio.enable;
        message = "Android sensor forwarding requires iio-sensor-proxy for the host sensors.";
      }
    ];
    environment.systemPackages = [ daemon ];
    # Waydroid binds this directory into the container for its HAL.
    systemd.tmpfiles.rules = [
      "d /run/waydroid-sensors 0755 root root -"
    ];
    systemd.services.waydroid-sensord = {
      description = "Serve host sensors to the Waydroid sensor HAL";
      wantedBy = [ "waydroid-container.service" ];
      after = [
        "iio-sensor-proxy.service"
        "waydroid-container.service"
      ];
      bindsTo = [ "waydroid-container.service" ];
      partOf = [ "waydroid-container.service" ];
      unitConfig.StartLimitIntervalSec = 0;
      serviceConfig = {
        ExecStart = "${daemon}/bin/waydroid-sensord --socket /run/waydroid-sensors/sensors.sock";
        Restart = "always";
        RestartSec = 2;
        NoNewPrivileges = true;
        UMask = "0077";
      };
    };
  };
}
