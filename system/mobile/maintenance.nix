{
  config,
  lib,
  pkgs,
  ...
}:

{
  options.mobile.maintenance.inhibitSuspend = lib.mkEnableOption "a temporary sleep inhibitor during remote phone maintenance";

  config = lib.mkIf config.mobile.maintenance.inhibitSuspend {
    systemd.services.mobile-maintenance-inhibit = {
      description = "Keep the phone awake for remote maintenance";
      wantedBy = [
        "multi-user.target"
        "systemd-logind.service"
      ];
      after = [ "systemd-logind.service" ];
      bindsTo = [ "systemd-logind.service" ];
      partOf = [ "systemd-logind.service" ];
      serviceConfig = {
        Type = "simple";
        ExecStart = "${pkgs.systemd}/bin/systemd-inhibit --what=sleep --mode=block --who=mobile-maintenance --why=Remote-maintenance ${pkgs.coreutils}/bin/sleep infinity";
        Restart = "always";
        RestartSec = 2;
      };
    };
  };
}
