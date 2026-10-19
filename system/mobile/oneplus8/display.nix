{
  config,
  lib,
  pkgs,
  ...
}:

let
  percent = config.mobile.oneplus8.bootBrightnessPercent;
  backlight = "systemd-backlight@backlight:ae94000.dsi.0.service";
in
{
  options.mobile.oneplus8.bootBrightnessPercent = lib.mkOption {
    type = lib.types.nullOr (lib.types.ints.between 1 100);
    default = 70;
    description = ''
      Initial Phosh slider brightness on each boot. Manual changes after login
      remain available. Set null to use the saved systemd-backlight value.
    '';
  };

  config.systemd.services.oneplus8-boot-brightness = lib.mkIf (percent != null) {
    description = "Set OnePlus 8 boot brightness before Phosh";
    wantedBy = [ "multi-user.target" ];
    wants = [ backlight ];
    after = [ backlight ];
    before = [ "phosh.service" ];
    unitConfig.ConditionPathExists = "/sys/class/backlight/ae94000.dsi.0/brightness";
    serviceConfig = {
      Type = "oneshot";
      RemainAfterExit = true;
      TimeoutStartSec = 5;
      ExecStart = "${pkgs.python3}/bin/python3 ${./boot-brightness.py} ${toString percent}";
    };
  };
}
