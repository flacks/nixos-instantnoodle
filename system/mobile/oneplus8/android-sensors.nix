{
  config,
  lib,
  pkgs,
  ...
}:

# Serve the host compass and raw vectors to the Waydroid sensor HAL over hwbinder.

let
  cfg = config.mobile.oneplus8.androidSensors;
  libssc = pkgs.callPackage ../../../pkgs/libssc { };
  daemon = pkgs.callPackage ../../../pkgs/waydroid-sensord { inherit libssc; };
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
    # Waydroid starts waydroid-sensord itself, in the container's hwbinder
    # context, and its presence on PATH is what stops the stub HAL from being
    # enabled. The container service runs with a minimal PATH, so add it there
    # explicitly rather than relying on the system profile.
    environment.systemPackages = [ daemon ];
    systemd.services.waydroid-container.path = [ daemon ];
  };
}
