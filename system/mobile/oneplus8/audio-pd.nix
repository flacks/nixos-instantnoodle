{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.audioPD;
  hexagonrpc = pkgs.callPackage ../../../pkgs/hexagonrpc { };
  control = "${pkgs.python3}/bin/python3 -B ${./audio-pd.py}";
  device = "dev-fastrpc\\x2dadsp.device";
  provision = pkgs.writeShellApplication {
    name = "oneplus8-provision-audio-pd";
    text = ''
      exec ${control} provision --state ${lib.escapeShellArg cfg.stateDirectory} "$@"
    '';
  };
in
{
  options.mobile.oneplus8.audioPD = {
    enable = lib.mkEnableOption "the OnePlus 8 static AudioPD firmware host";
    stateDirectory = lib.mkOption {
      type = lib.types.str;
      default = "/var/lib/oneplus8-audio-pd";
      description = ''
        Private, provisioned stock voice libraries and AVS configuration.
        Provision with oneplus8-provision-audio-pd before starting the service.
        No Android partition is mounted by the runtime service.
      '';
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = config.mobile.development.voiceAudio;
        message = "OnePlus 8 AudioPD requires the voice kernel's reserved heap and VMIDs.";
      }
      {
        assertion = builtins.match "/var/lib/[a-zA-Z0-9_-]+" cfg.stateDirectory != null;
        message = "OnePlus 8 AudioPD state must be a directory directly under /var/lib.";
      }
    ];

    environment.systemPackages = [ provision ];

    # Bind the host to this domain's device lifetime. Device reappearance starts
    # it again; this does not imply recovery of the separate voice mailbox.
    services.udev.extraRules = ''
      SUBSYSTEM=="misc", KERNEL=="fastrpc-adsp", TAG+="systemd", ENV{SYSTEMD_WANTS}+="oneplus8-audio-pd.service"
    '';

    systemd.services.oneplus8-audio-pd = {
      description = "Read-only FastRPC firmware host for OnePlus 8 AudioPD";
      bindsTo = [ device ];
      after = [
        device
        "local-fs.target"
      ];
      unitConfig = {
        RequiresMountsFor = cfg.stateDirectory;
        StartLimitIntervalSec = 120;
        StartLimitBurst = 3;
      };
      serviceConfig = {
        Type = "exec";
        ExecStartPre = "${control} check --state ${cfg.stateDirectory}";
        ExecStart = "${hexagonrpc}/bin/hexagonrpcd -a -f /dev/fastrpc-adsp -R ${cfg.stateDirectory}/root";
        Restart = "on-failure";
        RestartSec = 5;
        TimeoutStartSec = 30;
        TimeoutStopSec = 10;
        NoNewPrivileges = true;
        ProtectSystem = "strict";
        ProtectHome = true;
        ProtectKernelModules = true;
        ProtectKernelTunables = true;
        ProtectControlGroups = true;
        DevicePolicy = "closed";
        DeviceAllow = [ "/dev/fastrpc-adsp rw" ];
        ReadOnlyPaths = [ cfg.stateDirectory ];
        UMask = "0077";
        LimitCORE = 0;
      };
    };

    # Building this unit permits a targeted live trial without switching the
    # whole system or starting the other, still experimental voice helpers.
    system.build.oneplus8AudioPDService = config.systemd.units."oneplus8-audio-pd.service".unit;
  };
}
