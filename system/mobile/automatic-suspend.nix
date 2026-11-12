{
  config,
  lib,
  ...
}:
let
  cfg = config.mobile.phosh.automaticSuspend;
in
{
  imports = [ ./maintenance.nix ];

  options.mobile.phosh.automaticSuspend = {
    enable = lib.mkEnableOption "user-changeable GNOME battery-only automatic-suspend defaults";
    batteryIdleTimeout = lib.mkOption {
      type = lib.types.ints.between 1 2147483647;
      default = 300;
      example = 600;
      description = ''
        Default battery idle delay in seconds. GNOME Settings can change the
        delay or disable automatic suspend; existing user settings take priority.
        External power defaults to staying awake.
      '';
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = config.services.xserver.desktopManager.phosh.enable;
        message = "The Phosh automatic-suspend defaults require an enabled Phosh desktop.";
      }
      {
        assertion = !config.mobile.maintenance.inhibitSuspend;
        message = "Automatic suspend requires the remote-maintenance sleep blocker to be disabled explicitly.";
      }
    ];

    # Defaults only: no locks, activation-time writer or separate idle daemon.
    programs.dconf.profiles.user.databases = [
      {
        lockAll = false;
        settings."org/gnome/settings-daemon/plugins/power" = {
          sleep-inactive-battery-type = "suspend";
          sleep-inactive-battery-timeout = lib.gvariant.mkInt32 cfg.batteryIdleTimeout;
          sleep-inactive-ac-type = "nothing";
        };
      }
    ];
  };
}
