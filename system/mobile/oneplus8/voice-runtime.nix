{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.voiceRuntime;
  package = pkgs.callPackage ../../../pkgs/oneplus8-voice-runtime {
    hostPCM = config.mobile.oneplus8.voicePCM.enable;
  };
  kernel = config.mobile.boot.stage-1.kernel.package;
  manifest =
    pkgs.runCommand "oneplus8-voice-boot-manifest.json"
      {
        nativeBuildInputs = [ (pkgs.python3.withPackages (p: [ p.pyelftools ])) ];
      }
      ''
        python3 -B ${../../../pkgs/oneplus8-voice-runtime/manifest.py} \
          ${kernel} ${config.system.build.oneplus8VoiceModules} ${kernel.modDirVersion} \
          ${lib.optionalString config.hardware.embeddedSdx55.operationalRecovery.enable "--operational-modem"} > "$out"
      '';
in
{
  options.mobile.oneplus8.voiceRuntime = {
    enable = lib.mkEnableOption "continuous call audio for a qualified OnePlus 8 boot";
    prepareAtBoot = lib.mkEnableOption "automatic preparation on the matching voice kernel";
    calibrationArchiveVersion = lib.mkOption {
      type = lib.types.enum [ 1 2 ];
      default = 1;
      description = "Version of the locally supplied OnePlus 8 voice calibration header archive.";
    };
    qualificationFile = lib.mkOption {
      type = lib.types.str;
      default = "/run/oneplus8-voice-qualification.json";
      description = "Root-owned identities and boot ID from voice kernel qualification.";
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = config.mobile.development.voiceAudio;
        message = "Continuous OnePlus 8 voice support requires the qualified voice kernel.";
      }
    ];
    mobile.oneplus8.audioPD.enable = true;
    systemd.services.oneplus8-voice-runtime = {
      description = "Continuous OnePlus 8 call audio";
      # A later D-Bus activation of ModemManager must also start its voice
      # consumers if an earlier boot dependency failed before preparation.
      wantedBy = lib.optionals cfg.prepareAtBoot [
        "multi-user.target"
        "ModemManager.service"
      ];
      partOf = [ "ModemManager.service" ];
      requires = [
        "oneplus8-audio-pd.service"
        "ModemManager.service"
      ]
      ++ lib.optional cfg.prepareAtBoot "oneplus8-voice-prepare.service";
      after = [
        "oneplus8-audio-pd.service"
        "ModemManager.service"
      ]
      ++ lib.optional cfg.prepareAtBoot "oneplus8-voice-prepare.service";
      onFailure = [ "oneplus8-voice-unavailable.service" ];
      # No automatic restart over a lost remote endpoint or quarantined DMA.
      # Boot preparation is separately opt-in until cold startup is qualified.
      serviceConfig = {
        Type = "notify";
        ExecStart = "${package}/bin/oneplus8-voice-runtime --qualification ${cfg.qualificationFile}";
        Restart = "no";
        # Keep the existing DSP startup budget after the bounded modem wait.
        TimeoutStartSec = 90;
        TimeoutStopSec = 70;
        KillMode = "mixed";
        RuntimeDirectory = "oneplus8-voice-runtime";
        RuntimeDirectoryMode = "0700";
        RuntimeDirectoryPreserve = true;
        UMask = "0077";
        LimitCORE = 0;
      };
    };
    systemd.services.oneplus8-voice-prepare = lib.mkIf cfg.prepareAtBoot {
      description = "Prepare matching OnePlus 8 voice firmware interfaces";
      # A staged kernel's manifest must not replace this boot's qualification.
      restartIfChanged = false;
      requires = [ "oneplus8-audio-pd.service" ];
      after = [
        "oneplus8-audio-pd.service"
        "ModemManager.service"
      ];
      onFailure = [ "oneplus8-voice-unavailable.service" ];
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        ExecStart = "${package}/bin/oneplus8-voice-prepare --manifest ${manifest} --qualification ${cfg.qualificationFile}";
        TimeoutStartSec = 150;
        UMask = "0077";
        LimitCORE = 0;
      };
    };
    systemd.services.oneplus8-voice-unavailable = {
      description = "Report unavailable phone call audio";
      serviceConfig = {
        Type = "oneshot";
        User = config.services.xserver.desktopManager.phosh.user;
        ExecStart = pkgs.writeShellScript "oneplus8-voice-notify" ''
          desktop_uid=$(${pkgs.coreutils}/bin/id -u)
          export XDG_RUNTIME_DIR="/run/user/$desktop_uid"
          export DBUS_SESSION_BUS_ADDRESS="unix:path=$XDG_RUNTIME_DIR/bus"
          exec ${pkgs.libnotify}/bin/notify-send --urgency=critical "Call audio unavailable" "The voice service stopped. Calls will have no audio until support is restored."
        '';
      };
    };
    system.build.oneplus8VoiceRuntimeService =
      config.systemd.units."oneplus8-voice-runtime.service".unit;
    system.build.oneplus8VoiceRuntime = package;
    system.build.oneplus8VoiceUnavailableService =
      config.systemd.units."oneplus8-voice-unavailable.service".unit;
    system.build.oneplus8VoiceBootManifest = lib.mkIf cfg.prepareAtBoot manifest;
  };
}
