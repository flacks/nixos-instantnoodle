{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.touchWake;
  runtime = pkgs.callPackage ../../../pkgs/oneplus8-tap-wake/runtime.nix { };
  modePath = "/sys/bus/i2c/devices/13-0048/gesture_mode";
  restore = pkgs.writeShellScript "oneplus8-touch-wake-restore" ''
    if [ -e ${modePath} ]; then
      printf '0\n' > ${modePath}
    fi
  '';
in
{
  options.mobile.oneplus8.touchWake.enable =
    lib.mkEnableOption "proximity-gated screen wake from low-power touch gestures";

  config = lib.mkIf cfg.enable {
    nixpkgs.overlays = [
      (_final: previous: {
        phosh-mobile-settings = previous.phosh-mobile-settings.overrideAttrs (old: {
          patches = (old.patches or [ ]) ++ [ ../../../pkgs/oneplus8-tap-wake/mobile-settings.patch ];
          preFixup = (old.preFixup or "") + ''
            gappsWrapperArgs+=(--prefix XDG_DATA_DIRS : ${runtime}/share)
          '';
        });
      })
    ];
    environment.systemPackages = [ runtime ];
    services.udev.extraRules = ''
      SUBSYSTEM=="input", KERNEL=="event*", ATTRS{name}=="s6sy761 Wake Gestures", GROUP="users", MODE="0660", SYMLINK+="input/oneplus8-wake-gestures"
      ACTION=="add|bind", SUBSYSTEM=="i2c", KERNEL=="13-0048", TEST=="gesture_mode", RUN+="${pkgs.coreutils}/bin/chgrp users /sys%p/gesture_mode", RUN+="${pkgs.coreutils}/bin/chmod 0660 /sys%p/gesture_mode"
    '';
    systemd.user.services.oneplus8-touch-wake = {
      description = "Proximity-gated touch wake";
      wantedBy = [ "graphical-session.target" ];
      partOf = [ "graphical-session.target" ];
      after = [ "graphical-session-pre.target" ];
      unitConfig = {
        ConditionPathExists = modePath;
        StartLimitIntervalSec = 0;
      };
      serviceConfig = {
        ExecStart = "${runtime}/bin/oneplus8-touch-wake --mode-path ${modePath} --input /dev/input/oneplus8-wake-gestures --settings";
        ExecStopPost = restore;
        Restart = "always";
        RestartSec = 1;
        TimeoutStopSec = 5;
        NoNewPrivileges = true;
        UMask = "0077";
        LimitCORE = 0;
      };
    };
    system.build.oneplus8TouchWake = runtime;
  };
}
