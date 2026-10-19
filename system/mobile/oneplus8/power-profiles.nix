{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.powerProfiles;
in
{
  options.mobile.oneplus8.powerProfiles = {
    enable = lib.mkEnableOption "OnePlus 8 CPU/GPU power profiles" // {
      default = true;
    };
    cpuSaverPercent = lib.mkOption {
      type = lib.types.ints.between 25 100;
      default = 65;
      description = "Power Saver CPU ceiling as a percentage of each cluster's maximum clock.";
    };
    gpuSaverPercent = lib.mkOption {
      type = lib.types.ints.between 25 100;
      default = 70;
      description = "Power Saver GPU ceiling as a percentage of its maximum clock.";
    };
  };

  config = lib.mkIf cfg.enable {
    nixpkgs.overlays = [
      (final: previous: {
        phosh = import ../../../pkgs/phosh-power-profiles {
          package = previous.phosh;
          inherit (final) python3;
        };
      })
    ];
    programs.dconf.profiles.user.databases = [
      {
        # Preserve Phosh's desktop-specific defaults when extending the list.
        # A plain GSettings query outside the Phosh session reports an empty
        # list and misses these upstream defaults.
        settings."sm/puri/phosh/plugins".quick-settings = [
          "wifi-hotspot-quick-setting"
          "mobile-data-quick-setting"
          "power-profile-quick-setting"
        ];
      }
    ];
    services.power-profiles-daemon = {
      enable = true;
      package = pkgs.callPackage ../../../pkgs/power-profiles-oneplus8 {
        inherit (cfg) cpuSaverPercent gpuSaverPercent;
      };
    };
    # Re-applying the fixed boot governor on an unrelated switch would override
    # the selected profile. Stage 1 retains its existing schedutil boot default.
    systemd.services.cpufreq.restartIfChanged = false;
    systemd.services.power-profiles-daemon = {
      wantedBy = [ "graphical.target" ];
      after = [ "cpufreq.service" ];
      # The daemon defaults to Balanced on first use and restores the user's
      # choice from /var/lib/power-profiles-daemon/state.ini on later starts.
      # Do not set a profile during activation or overwrite that saved state.
      # Charging speed/thresholds remain under the existing charger and UPower
      # policy; switching a performance profile only adjusts CPU/GPU behavior.
      serviceConfig.ExecStart = [
        ""
        "${config.services.power-profiles-daemon.package}/libexec/power-profiles-daemon --block-action=trickle_charge"
      ];
    };
  };
}
