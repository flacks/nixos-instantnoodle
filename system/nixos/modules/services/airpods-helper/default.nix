{
  config,
  lib,
  pkgs,
  ...
}:

let
  inherit (lib)
    mkEnableOption
    mkIf
    mkOption
    ;
  inherit (lib.types) bool package str;

  cfg = config.module.services.airpods-helper;
in
{
  options.module.services.airpods-helper = {
    enable = mkEnableOption "AirPods controls and status over D-Bus";

    package = mkOption {
      type = package;
      default = pkgs.callPackage ../../../../../pkgs/airpods-helper { };
      description = "airpods-helper package to use.";
    };

    user = mkOption {
      type = str;
      default = config.services.xserver.desktopManager.phosh.user;
      description = "Interactive user whose session runs the AirPods daemon.";
    };

    autoStart = mkOption {
      type = bool;
      default = true;
      description = "Start the AirPods daemon with the user's session.";
    };

    enableAvrcpPlayer = mkOption {
      type = bool;
      default = true;
      description = "Enable WirePlumber's dummy AVRCP player for stem media controls.";
    };
  };

  config = mkIf cfg.enable {
    assertions = [
      {
        assertion = config.hardware.bluetooth.enable;
        message = "module.services.airpods-helper requires hardware.bluetooth.enable.";
      }
      {
        assertion = builtins.hasAttr cfg.user config.users.users;
        message = "module.services.airpods-helper.user must name an existing user.";
      }
    ];

    environment.systemPackages = [ cfg.package ];

    users.groups.airpods-helper = { };
    users.users.${cfg.user}.extraGroups = [ "airpods-helper" ];

    security.wrappers.airpods-daemon = {
      source = lib.getExe' cfg.package "airpods-daemon";
      capabilities = "cap_net_admin,cap_net_raw+ep";
      owner = "root";
      group = "airpods-helper";
      permissions = "u+rx,g+x";
    };

    systemd.user.services.airpods-helper = {
      description = "AirPods control daemon";
      # Upstream's doctor and service instructions use this unit name.
      aliases = [ "airpods-daemon.service" ];
      wantedBy = lib.optionals cfg.autoStart [ "default.target" ];
      after = [ "dbus.socket" ];
      unitConfig.ConditionUser = cfg.user;
      serviceConfig = {
        ExecStart = "${config.security.wrapperDir}/airpods-daemon";
        Restart = "on-failure";
        RestartSec = "5s";
      };
    };

    services.pipewire.wireplumber.extraConfig."51-airpods-avrcp" = mkIf cfg.enableAvrcpPlayer {
      "monitor.bluez.properties"."bluez5.dummy-avrcp-player" = true;
    };
  };
}
