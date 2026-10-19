{ inputs }:

{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.voicePCM;
  kernel = config.mobile.boot.stage-1.kernel.package;
  package = pkgs.callPackage ../../../pkgs/oneplus8-voice-pcm {
    inherit kernel;
    ownerFixture = "${inputs.mobile-nixos-oneplus8}/devices/families/sm8250-mainline/kernel/tests/q6voice-pcm-test.py";
  };
  manifest =
    pkgs.runCommand "oneplus8-voice-pcm-manifest.json"
      {
        nativeBuildInputs = [ (pkgs.python3.withPackages (p: [ p.pyelftools ])) ];
      }
      ''
        python3 -B - ${kernel} ${package} ${kernel.modDirVersion} > "$out" <<'PY'
        import hashlib, json, sys
        from pathlib import Path
        from elftools.elf.elffile import ELFFile
        kernel, package = map(Path, sys.argv[1:3])
        release = sys.argv[3]
        core = kernel / 'lib/modules' / release / 'kernel/sound/soc/qcom/qdsp6'
        endpoint = package / 'lib/modules' / release / 'extra/oneplus8_voice_pcm.ko'
        topology = endpoint.with_name('oneplus8_voice_pcm_topology.ko')
        def note(path):
            with path.open('rb') as source:
                elf = ELFFile(source)
                assert elf.header['e_machine'] == 'EM_AARCH64'
                return hashlib.sha256(elf.get_section_by_name('.note.gnu.build-id').data()).hexdigest()
        names = ('q6core', 'q6voice', 'q6voice-dai', 'q6voice-common', 'q6mvm', 'q6cvs', 'q6cvp', 'q6voice-pcm')
        print(json.dumps({'kernel': str(kernel),
                          'core': {name.replace('-', '_'): note(core / (name + '.ko')) for name in names},
                          'module': str(endpoint), 'sha256': hashlib.sha256(endpoint.read_bytes()).hexdigest(),
                          'note_sha256': note(endpoint),
                          'topology': {'module': str(topology),
                                       'sha256': hashlib.sha256(topology.read_bytes()).hexdigest(),
                                       'note_sha256': note(topology)}}, indent=2))
        PY
      '';
in
{
  options.mobile.oneplus8.voicePCM.enable =
    lib.mkEnableOption "experimental modem PCM hardware qualification";
  options.mobile.oneplus8.voicePCM.routeExecutor.enable =
    lib.mkEnableOption "the supervised call-bound PCM route executor";

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion =
          config.mobile.development.voiceHostPCM && config.mobile.oneplus8.voiceRuntime.prepareAtBoot;
        message = "Modem PCM requires the host-PCM kernel and qualified native voice boot preparation.";
      }
      {
        assertion = config.boot.kernelPackages.kernel == kernel;
        message = "Modem PCM requires the same kernel for stage 1 and stage-2 modules.";
      }
    ];
    boot.extraModulePackages = [ package ];
    # This is a call-only card. ACP probing would open it outside a call and
    # could independently stop one half of the shared duplex owner.
    services.pipewire.wireplumber.extraConfig."52-oneplus8-modem-pcm"."monitor.alsa.rules" = [
      {
        matches = [ { "api.alsa.card.name" = "Modem Voice"; } ];
        actions.update-props."device.disabled" = true;
      }
    ];
    systemd.services.oneplus8-voice-pcm = {
      description = "Prepare qualified OnePlus 8 modem PCM endpoint";
      # Keep the endpoint associated with the currently booted kernel.
      restartIfChanged = false;
      requires = [ "oneplus8-voice-prepare.service" ];
      after = [ "oneplus8-voice-prepare.service" ];
      before = [ "oneplus8-voice-runtime.service" ];
      path = [
        pkgs.kmod
        pkgs.systemd
      ];
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        ExecStart = "${pkgs.python3}/bin/python3 -B ${../../../pkgs/oneplus8-voice-pcm/load.py} --manifest ${manifest} --qualification ${config.mobile.oneplus8.voiceRuntime.qualificationFile}";
        TimeoutStartSec = 30;
        UMask = "0077";
        LimitCORE = 0;
      };
      # Retain the leaf after stopping this unit. Active or uncertain DSP
      # sessions pin it; service lifecycle must never force an unload.
    };
    systemd.services.oneplus8-voice-runtime.requires = [ "oneplus8-voice-pcm.service" ];
    systemd.services.oneplus8-voice-runtime.after = [ "oneplus8-voice-pcm.service" ];
    system.build.oneplus8VoicePCM = package;
    system.build.oneplus8VoicePCMManifest = manifest;
    # A separately built qualification tool; absent from the system app set.
    system.build.oneplus8VoicePipeWire = pkgs.callPackage ../../../pkgs/oneplus8-voice-pipewire {
      pipewire = config.services.pipewire.package;
    };
    system.build.oneplus8VoiceRoute = pkgs.callPackage ../../../pkgs/oneplus8-voice-route {
      bridgePackage = config.system.build.oneplus8VoicePipeWire;
      runtimePackage = config.system.build.oneplus8VoiceRuntime;
      pipewire = config.services.pipewire.package;
    };
    systemd.services.oneplus8-voice-route = lib.mkIf cfg.routeExecutor.enable {
      description = "Supervised OnePlus 8 call route executor";
      # Its module manifest belongs to the running kernel, not a staged image.
      # Apply runtime updates with an explicit, quiesced service restart.
      restartIfChanged = false;
      wantedBy = [
        "multi-user.target"
        "ModemManager.service"
      ];
      partOf = [ "oneplus8-voice-runtime.service" ];
      bindsTo = [
        "oneplus8-voice-runtime.service"
        "oneplus8-audio-pd.service"
        "ModemManager.service"
      ];
      after = [
        "oneplus8-voice-runtime.service"
        "oneplus8-voice-pcm.service"
        "ModemManager.service"
      ];
      onFailure = [ "oneplus8-voice-unavailable.service" ];
      serviceConfig = {
        Type = "notify";
        ExecStart = "${config.system.build.oneplus8VoiceRoute}/bin/oneplus8-voice-route --qualification ${config.mobile.oneplus8.voiceRuntime.qualificationFile} --manifest ${manifest} --user ${lib.escapeShellArg config.services.xserver.desktopManager.phosh.user}";
        Restart = "no";
        KillMode = "mixed";
        TimeoutStartSec = 30;
        TimeoutStopSec = 60;
        RuntimeDirectory = "oneplus8-voice-route";
        RuntimeDirectoryMode = "0711";
        RuntimeDirectoryPreserve = true;
        UMask = "0077";
        LimitCORE = 0;
      };
    };
  };
}
