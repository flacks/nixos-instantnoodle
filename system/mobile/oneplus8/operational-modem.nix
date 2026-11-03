{
  config,
  lib,
  pkgs,
  ...
}:

let
  enabled = config.hardware.embeddedSdx55.operationalRecovery.enable;
  modeOption = "mhi_pci_generic.operational_recovery";
  pmicOption = "mhi_pci_generic.operational_pmic_reset";
  supervisor = config.system.build.embeddedSdx55Boot;
  kernel = config.mobile.boot.stage-1.kernel.package;
  loader = lib.findFirst (
    p: lib.getName p == "mhi-sahara-manifest-loader"
  ) null config.environment.systemPackages;
  # Match the coordinator's bounded service graph. Instance identities include
  # the hardware generation and a fresh nonce; an old manager job can never
  # acquire a replacement generation's unit name.
  roles = [
    "embedded-sdx55-efs-service"
    "embedded-sdx55-runtime"
    "embedded-sdx55-online"
    "embedded-sdx55-location-restore"
    "ModemManager"
    "oneplus8-ims"
    "oneplus8-voice-prepare"
    "oneplus8-voice-pcm"
    "oneplus8-voice-runtime"
    "oneplus8-voice-route"
  ];
  dependency =
    name:
    if lib.elem name (map (role: "${role}.service") roles) then
      "${lib.removeSuffix ".service" name}@%i.service"
    else
      name;
  dependencies =
    names: map dependency (lib.filter (name: name != "embedded-sdx55-boot-transfer.service") names);
  # Generation-owned peers must only be started/stopped by the journalled
  # coordinator. A Requires/Wants edge can start an unadmitted peer, while
  # BindsTo/PartOf can tear one down before the kernel's DMA retirement fence.
  # Retain stable platform/device dependencies and peer ordering separately.
  stableDependencies =
    names:
    dependencies (lib.filter (name: !(lib.elem name (map (role: "${role}.service") roles))) names);
  template =
    role:
    let
      source = config.systemd.services.${role};
      runtime = role == "embedded-sdx55-runtime";
      manager = role == "ModemManager";
    in
    {
      inherit (source) description path;
      # The evaluated path already contains NixOS's defaults. Generate PATH
      # once for the instance instead of copying the original generated value
      # and appending a second default path during the new submodule merge.
      enableDefaultPath = false;
      environment =
        builtins.removeAttrs source.environment [ "PATH" ]
        // lib.optionalAttrs (role == "oneplus8-voice-route") {
          ONEPLUS8_VOICE_RUNTIME_UNIT = "oneplus8-voice-runtime@%i.service";
        };
      restartIfChanged = false;
      stopIfChanged = false;
      # ExecStart/Pre/Post below are the already generated script paths.
      # Copying script/preStart too would generate and run each effect twice.
      after =
        dependencies source.after
        ++ lib.optional runtime "embedded-sdx55-efs-service@%i.service"
        ++ lib.optionals manager [
          "polkit.service"
          "dbus.socket"
        ];
      before = dependencies source.before;
      requires = stableDependencies source.requires ++ lib.optional manager "dbus.socket";
      wants = stableDependencies source.wants ++ lib.optional manager "polkit.service";
      bindsTo = stableDependencies source.bindsTo;
      partOf = stableDependencies source.partOf;
      # NixOS has already rendered these from the static service's typed
      # fields. Regenerate them from the remapped instance fields above;
      # retaining them would reintroduce static owners and switch metadata.
      unitConfig = builtins.removeAttrs source.unitConfig [
        "After"
        "Before"
        "Requires"
        "Requisite"
        "Wants"
        "BindsTo"
        "PartOf"
        "Conflicts"
        "OnFailure"
        "OnSuccess"
        "Upholds"
        "StartLimitBurst"
        "StartLimitIntervalSec"
        "X-RestartIfChanged"
        "X-StopIfChanged"
        "X-ReloadIfChanged"
        "X-NotSocketActivated"
      ];
      serviceConfig =
        builtins.removeAttrs source.serviceConfig (lib.optional manager "BusName")
        // {
          ExecCondition = [
            "${supervisor}/bin/embedded-sdx55-boot --operational-service-gate %n"
          ]
          ++ (source.serviceConfig.ExecCondition or [ ]);
          Restart = "no";
        }
        // lib.optionalAttrs runtime {
          # The coordinator owns Mission proof and the runtime ACK receipt.
          # Neither the static boot unit nor its old readiness journal applies.
          ExecStartPre = [ ];
          ExecStartPost = [ ];
        }
        // lib.optionalAttrs manager {
          # systemd reserves BusName while a unit is loaded, even when stopped.
          # Old and never-started generations must coexist during drain. The
          # coordinator binds bus ownership to this invocation before its
          # startup receipt, retaining the old Type=dbus readiness boundary.
          Type = "exec";
          User = "root";
          NoNewPrivileges = true;
          ProtectSystem = true;
          ProtectHome = true;
          PrivateTmp = true;
          CapabilityBoundingSet = [
            "CAP_SYS_ADMIN"
            "CAP_NET_ADMIN"
          ];
          RestrictAddressFamilies = [
            "AF_NETLINK"
            "AF_UNIX"
            "AF_QIPCRTR"
          ];
        };
    };
in
{
  config = lib.mkMerge [
    {
      # Ownership changes in either direction require matching immutable boot
      # mode before the switch helper can change any old service owner.
      system.preSwitchChecks.oneplus8OperationalKernelMode = import ./operational-switch-check.nix {
        inherit lib;
        operational = enabled;
      };
    }
    (lib.mkIf enabled {
      # Expose the known board's NM intent control even when cold Off or a lost
      # modem means there is no current MM object. Generic Phosh stays unchanged.
      nixpkgs.overlays = [
        (final: previous: {
          # Preserve Phosh's original dependency override API for the existing
          # schema/minimal wrappers further up the package chain.
          phosh = import ../../../pkgs/phosh-cellular-intent {
            phosh = previous.phosh;
            inherit (final) lib python3;
          };
        })
      ];
      assertions = [
        {
          assertion =
            config.hardware.embeddedSdx55.bootTransfer.enable
            && !config.hardware.embeddedSdx55.bootTransfer.recoverDebugMode
            && (kernel.features.operationalModemRecovery or false)
            && loader != null
            && (loader.features.inheritedSaharaTransport or false)
            && (supervisor.features.operationalCoordinator or false);
          message = "Operational modem recovery requires the qualified kernel, inherited-fd loader and sole coordinator.";
        }
        {
          assertion =
            lib.filter (p: p == modeOption || lib.hasPrefix "${modeOption}=" p) config.boot.kernelParams
            == [ "${modeOption}=1" ];
          message = "Operational modem startup requires exactly one enabled kernel-mode parameter.";
        }
        {
          assertion = kernel.features.operationalPmicReset or false;
          message = "Operational recovery requires the qualified retained PMIC reset kernel.";
        }
        {
          assertion =
            lib.filter (p: p == pmicOption || lib.hasPrefix "${pmicOption}=" p) config.boot.kernelParams
            == [ pmicOption ];
          message = "Operational recovery requires exactly one bare PMIC reset boot option.";
        }
        {
          assertion =
            config.services.xserver.desktopManager.phosh.package.features.declaredCellularIntent or false;
          message = "Operational recovery requires Phosh's declared-hardware Cellular intent control.";
        }
        {
          assertion =
            config.mobile.oneplus8.voiceRuntime.enable
            && config.mobile.oneplus8.voiceRuntime.prepareAtBoot
            && config.mobile.oneplus8.voicePCM.enable
            && config.mobile.oneplus8.voicePCM.routeExecutor.enable
            && config.mobile.oneplus8.ims.enable
            && config.mobile.oneplus8.gnss.enable;
          message = "Operational modem Serving requires qualified data, IMS, voice, PCM routes and GNSS restoration.";
        }
        {
          assertion =
            (config.system.build.oneplus8VoiceRoute.features.generationBoundRuntimeOwner or false)
            && (config.system.build.oneplus8VoiceRoute.features.retiredRouteAdmission or false)
            &&
              (config.systemd.services."oneplus8-voice-route@".environment.ONEPLUS8_VOICE_RUNTIME_UNIT or "")
              == "oneplus8-voice-runtime@%i.service";
          message = "Operational call routes require the matching generation-bound voice-runtime instance.";
        }
      ];

      boot.kernelParams = [
        "${modeOption}=1"
        pmicOption
      ];
      # This mode deliberately defers all MHI children until stage 2. They cannot
      # autoload their drivers during the initrd as normal startup did, and the
      # stage-1 module tree is then gone. Register clients before the inert PCI
      # owner and before the coordinator installs its dynamic WWAN device filter.
      mobile.boot.stage-1.kernel.modules = lib.mkAfter [
        "mhi_efs"
        "mhi_wwan_ctrl"
        "mhi_net"
        "qrtr_mhi"
        "mhi_pci_generic"
      ];
      # These are part of the exact baseline used for native kernel and lifetime
      # qualification. Keep the opt-in path reproducible rather than silently
      # rebasing it onto an older power-management patch selection.
      mobile.development = {
        cpuMemoryActiveOnly = lib.mkDefault true;
        gmuSupplierSync = lib.mkDefault true;
      };

      # This phase restores unresolved AFW ownership before the new manager
      # starts. It does not enable location or remove an unresolved GNSS journal.
      systemd.services = lib.mkMerge [
        {
          embedded-sdx55-location-restore = {
            description = "Restore retained GNSS permissions before modem publication";
            serviceConfig = {
              Type = "oneshot";
              RemainAfterExit = true;
              ExecStart = "${config.networking.modemmanager.package}/lib/ModemManager/mm-gnss-restore";
              TimeoutStartSec = 75;
              StateDirectory = "ModemManager/gnss";
              StateDirectoryMode = "0700";
              UMask = "0077";
              LimitCORE = 0;
            };
          };
        }
        (lib.genAttrs roles (_: {
          enable = lib.mkForce false;
        }))
        (lib.listToAttrs (
          map (role: {
            name = "${role}@";
            value =
              template role
              // lib.optionalAttrs (role == "embedded-sdx55-online") {
                environment =
                  builtins.removeAttrs config.systemd.services.embedded-sdx55-online.environment [ "PATH" ]
                  // {
                    EMBEDDED_SDX55_RUNTIME = "embedded-sdx55-runtime@%i.service";
                    EMBEDDED_SDX55_EFS = "embedded-sdx55-efs-service@%i.service";
                  };
              };
          }) roles
        ))
        {
          embedded-sdx55-operational = {
            description = "Generation-owned embedded modem recovery";
            wantedBy = [ "multi-user.target" ];
            wants = [ "NetworkManager.service" ];
            after = [
              "local-fs.target"
              "dbus.service"
              "NetworkManager.service"
              "systemd-modules-load.service"
            ];
            restartIfChanged = false;
            stopIfChanged = false;
            environment.EMBEDDED_SDX55_VOICE_QUALIFICATION =
              config.mobile.oneplus8.voiceRuntime.qualificationFile;
            serviceConfig = {
              Type = "notify";
              ExecStart = "${supervisor}/bin/embedded-sdx55-boot --operational-coordinator";
              Restart = "on-failure";
              RestartSec = 5;
              # Wait for the admitted worker to join before releasing its flock.
              TimeoutStopSec = "infinity";
              KillMode = "mixed";
              RuntimeDirectory = "embedded-sdx55-boot";
              RuntimeDirectoryMode = "0700";
              RuntimeDirectoryPreserve = true;
              User = "root";
              Group = "root";
              UMask = "0077";
              LimitCORE = 0;
              NoNewPrivileges = true;
              CapabilityBoundingSet = "CAP_SYS_ADMIN";
              AmbientCapabilities = "";
              # Preserve the manifest loader's device boundary. The ordinary
              # EFS service has its own read-only backing-device filter.
              DevicePolicy = "closed";
              DeviceAllow = [
                "char-wwan_port rw"
                "/dev/disk/by-partlabel/mdmddr r"
                "/dev/disk/by-partlabel/mdm1m9kefs1 r"
                "/dev/disk/by-partlabel/mdm1m9kefs2 r"
                "/dev/disk/by-partlabel/mdm1m9kefs3 r"
              ];
              ProtectSystem = "full";
              ProtectHome = true;
              PrivateTmp = true;
            };
          };
        }
      ];
    })
  ];
}
