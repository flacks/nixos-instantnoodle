{
  config,
  lib,
  pkgs,
  ...
}:

let
  inherit (lib)
    escapeShellArgs
    mkEnableOption
    mkIf
    mkOption
    optional
    optionals
    ;
  inherit (lib.types)
    nullOr
    package
    strMatching
    ;

  cfg = config.module.services.qsee-supplicant;
  statePath = "/var/lib/${cfg.stateDirectory}";
in
{
  options.module.services.qsee-supplicant = {
    enable = mkEnableOption "the QSEECOM filesystem and optional RPMB and UTC listeners";

    utc = mkEnableOption ''
      the wall-clock UTC listener required by legacy Keymaster key generation.
      This supplies ordinary timestamp metadata, not trusted authentication time
    '';

    package = mkOption {
      type = package;
      default = pkgs.callPackage ../../../../../pkgs/qsee-supplicant { };
      defaultText = lib.literalExpression "pkgs.callPackage ./pkgs/qsee-supplicant { }";
      description = "Listener package with single-attempt startup and systemd readiness support.";
    };

    rpmbDevice = mkOption {
      type = nullOr (strMatching "/dev/[a-zA-Z0-9_/:.-]+");
      default = null;
      example = "/dev/bsg/0:0:0:49476";
      description = ''
        UFS RPMB device for the trusted-app listener. Null disables RPMB access.
        Select the node belonging to this device; this does not provision an RPMB key.
      '';
    };

    stateDirectory = mkOption {
      type = strMatching "[a-zA-Z0-9_-]+(/[a-zA-Z0-9_-]+)*";
      default = "qsee-supplicant";
      example = "oneplus8-fingerprint-development/state";
      description = ''
        Private state directory below /var/lib. Populate it with this device's
        own calibration and trusted-app state before using a fingerprint client.
        Store it on an encrypted filesystem when it contains biometric state.
      '';
    };

    teeDevice = mkOption {
      type = strMatching "/dev/teepriv[0-9]+";
      default = "/dev/teepriv0";
      description = "QSEECOM TEE listener device allowed through the service device policy.";
    };
  };

  config = mkIf cfg.enable {
    systemd.services.qsee-supplicant = {
      description = "QSEECOM trusted-app filesystem listeners";
      after = [ "systemd-modules-load.service" ];
      wantedBy = [ "multi-user.target" ];
      unitConfig = {
        ConditionPathExists = cfg.teeDevice;
        RequiresMountsFor = statePath;
      };
      serviceConfig = {
        Type = "notify";
        ExecStart = escapeShellArgs (
          [
            "${cfg.package}/bin/qsee-supplicant"
            "--once"
            "--state-dir"
            statePath
          ]
          ++ optional cfg.utc "--utc"
          ++ optionals (cfg.rpmbDevice != null) [
            "--rpmb-device"
            cfg.rpmbDevice
          ]
        );
        # An uncertain secure-world failure requires inspection, not a replay loop.
        Restart = "no";
        TimeoutStartSec = 20;
        TimeoutStopSec = 10;
        StateDirectory = cfg.stateDirectory;
        StateDirectoryMode = "0700";
        UMask = "0077";
        LimitCORE = 0;
        DevicePolicy = "closed";
        DeviceAllow = [ "${cfg.teeDevice} rw" ] ++ optional (cfg.rpmbDevice != null) "${cfg.rpmbDevice} rw";
        LockPersonality = true;
        MemoryDenyWriteExecute = true;
        NoNewPrivileges = true;
        PrivateTmp = true;
        ProtectControlGroups = true;
        ProtectHome = true;
        ProtectKernelModules = true;
        ProtectKernelTunables = true;
        ProtectSystem = "strict";
        RestrictAddressFamilies = [ "AF_UNIX" ];
        RestrictNamespaces = true;
      };
    };
  };
}
