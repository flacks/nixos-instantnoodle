{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.mobile.androidApps;
  phosh = config.services.xserver.desktopManager.phosh;
  python = pkgs.python3.withPackages (p: [ p.dbus-next ]);
  visibility = pkgs.callPackage ../../pkgs/waydroid-window-visibility { };
  program = pkgs.runCommand "waydroid-screen-power" { nativeBuildInputs = [ pkgs.dbus ]; } ''
    ${python}/bin/python ${./tests/waydroid-screen-power.py} ${./waydroid-screen-power.py}
    dbus-run-session --config-file=${pkgs.dbus}/share/dbus-1/session.conf -- \
      ${python}/bin/python ${./tests/waydroid-screen-power-dbus.py} ${./waydroid-screen-power.py}
    dbus-run-session --config-file=${pkgs.dbus}/share/dbus-1/session.conf -- \
      ${python}/bin/python ${./tests/waydroid-screen-power-visibility.py} ${./waydroid-screen-power.py}
    mkdir -p "$out/libexec"
    cp ${./waydroid-screen-power.py} "$out/libexec/waydroid-screen-power.py"
  '';
in
{
  options.mobile.androidApps = {
    displayPowerSync = lib.mkEnableOption "Android display sleep/wake following Phosh without freezing background apps";
    sleepWhenHidden = lib.mkOption {
      type = lib.types.bool;
      default = cfg.displayPowerSync && cfg.fullUi;
      description = ''
        Sleep the shared Android display when its Wayland window is positively
        hidden by another application or minimized. Background services and
        media continue running. Unknown visibility follows physical display power.
      '';
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = !cfg.displayPowerSync || phosh.enable;
        message = "Waydroid display-power synchronization requires Phosh.";
      }
      {
        assertion = !cfg.sleepWhenHidden || (cfg.displayPowerSync && cfg.fullUi);
        message = "Waydroid hidden-window sleep requires display-power synchronization and the shared full-UI window.";
      }
    ];
    systemd.services.waydroid-screen-power = lib.mkIf cfg.displayPowerSync {
      description = "Synchronize Android display power with Phosh";
      # Start only with an explicitly started Android container. Adding this
      # companion does not change or restart the running container's unit.
      wantedBy = [ "waydroid-container.service" ];
      after = [
        "waydroid-container.service"
        "phosh.service"
      ];
      bindsTo = [
        "waydroid-container.service"
        "phosh.service"
      ];
      partOf = [
        "waydroid-container.service"
        "phosh.service"
      ];
      unitConfig.StartLimitIntervalSec = 0;
      serviceConfig = {
        ExecStart = "${python}/bin/python ${program}/libexec/waydroid-screen-power.py serve --user ${lib.escapeShellArg phosh.user} --lxc-info ${pkgs.lxc}/bin/lxc-info --lxc-attach ${pkgs.lxc}/bin/lxc-attach ${lib.optionalString cfg.sleepWhenHidden "--visibility-helper ${visibility}/bin/waydroid-window-visibility"}";
        Restart = "always";
        RestartSec = 2;
        TimeoutStopSec = 20;
        NoNewPrivileges = true;
      };
    };
  };
}
