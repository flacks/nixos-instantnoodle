{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.phosh.remoteDesktop;
  phosh = config.services.xserver.desktopManager.phosh;
  settings = pkgs.writeText "phosh-wayvnc.conf" ''
    address=127.0.0.1
    port=5900
    enable_auth=false
  '';
  launcher = pkgs.writeShellApplication {
    name = "phosh-wayvnc";
    runtimeInputs = [ pkgs.coreutils ];
    text = ''
      XDG_RUNTIME_DIR="/run/user/$(id -u)"
      export XDG_RUNTIME_DIR
      export WAYLAND_DISPLAY=wayland-0

      for _ in $(seq 1 60); do
        [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ] && break
        sleep 1
      done
      if [ ! -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]; then
        echo "Waiting for the Phosh Wayland socket" >&2
        exit 1
      fi

      exec ${lib.getExe config.programs.wayvnc.package} \
        --config=${settings} --max-fps=30 \
        --name ${lib.escapeShellArg "Phosh on ${config.networking.hostName}"} \
        127.0.0.1
    '';
  };
in
{
  options.mobile.phosh.remoteDesktop.enable =
    lib.mkEnableOption "persistent SSH-tunneled WayVNC for Phosh";

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = phosh.enable && config.systemd.services.phosh.enable;
        message = "The mobile WayVNC service requires the direct Phosh session.";
      }
    ];
    programs.wayvnc.enable = true;
    # WayVNC 0.10.1 resumes capture when the panel's exclusive power
    # control request is rejected because Phosh already owns it.
    programs.wayvnc.package = pkgs.wayvnc.overrideAttrs (old: {
      patches =
        (old.patches or [ ])
        ++ lib.optional (lib.versionOlder old.version "0.10.1") ./wayvnc-power-fallback.patch;
    });

    # SSH owns authentication/encryption. Pin the loopback listener in both
    # the managed config and argv; do not load a user's wildcard-bind config.
    # No firewall opening is needed. A client sees the normal locked session
    # until its owner unlocks it.
    systemd.services.phosh-wayvnc = {
      description = "Loopback-only WayVNC for the phone's Phosh session";
      wantedBy = [ "phosh.service" ];
      after = [ "phosh.service" ];
      partOf = [ "phosh.service" ];
      unitConfig.StartLimitIntervalSec = 0;
      serviceConfig = {
        User = phosh.user;
        Group = phosh.group;
        ExecStart = lib.getExe launcher;
        Restart = "always";
        RestartSec = "3s";
        NoNewPrivileges = true;
        PrivateTmp = true;
      };
    };
  };
}
