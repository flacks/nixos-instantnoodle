{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.hardware.embeddedSdx55.bootTransfer;
  operational = config.hardware.embeddedSdx55.operationalRecovery.enable;
  rc2Recovery = cfg.recoverDebugMode && cfg.recoveryMethod == "rc2-power-cycle";
  loader = lib.findFirst (
    package: lib.getName package == "mhi-sahara-manifest-loader"
  ) null config.environment.systemPackages;
  kernel = config.mobile.boot.stage-1.kernel.package;
  supervisor = pkgs.callPackage ../../../pkgs/embedded-sdx55-boot { inherit loader kernel; };
  resetPath = "/sys/devices/platform/soc@0/1c10000.pcie/pci0002:00/0002:00:00.0/0002:01:00.0/reset";
  firmwareDirectory = "/etc/embedded-sdx55/firmware";
  manifestPath = "/etc/embedded-sdx55/image-manifest";
  manifest = ''
    sahara-image-manifest-v1
    6	firmware	apps.mbn	2632704
    8	firmware	qdsp6sw.mbn	84123868
    9	block	mdmddr	1048576
    16	block	mdm1m9kefs1	2097152
    17	block	mdm1m9kefs2	2097152
    20	block	mdm1m9kefs3	2097152
    21	firmware	sbl1.mbn	547904
    23	firmware	aop.mbn	154672
    25	firmware	tz.mbn	913408
    29	firmware	acdb.mbn	131112
    33	firmware	hyp.mbn	84416
    34	block	mdmddr	1048576
    36	firmware	multi_image_qti.mbn	12616
    37	firmware	multi_image.mbn	13232
    38	firmware	xbl_cfg.elf	65724
    40	firmware	apdp.mbn	13508
    41	firmware	devcfg.mbn	42515
    42	firmware	sec.elf	12368
  '';
in
{
  options.hardware.embeddedSdx55.bootTransfer.enable = lib.mkOption {
    type = lib.types.bool;
    default = false;
    description = ''
      Enable one reviewed, single-attempt userspace Sahara boot transfer for
      an embedded SDX55. This option does not enable runtime persistence.
    '';
  };

  options.hardware.embeddedSdx55.bootTransfer.recoverDebugMode =
    lib.mkEnableOption "one modem-only reset per boot after a validated Sahara debug HELLO";

  options.hardware.embeddedSdx55.operationalRecovery.enable =
    lib.mkEnableOption "the qualified generation-owned embedded modem recovery coordinator";

  options.hardware.embeddedSdx55.bootTransfer.recoveryMethod = lib.mkOption {
    type = lib.types.enum [
      "pci-bus"
      "rc2-power-cycle"
    ];
    default = "pci-bus";
    description = "Reviewed controller reset backend; OnePlus 8 boot recovery uses RC2 power cycling.";
  };

  config = {
    assertions = [
      {
        assertion =
          !cfg.enable
          || lib.any (
            package: lib.getName package == "mhi-sahara-manifest-loader"
          ) config.environment.systemPackages;
        message = "Loader service enabled without mhi-sahara-manifest-loader in the system closure";
      }
      {
        assertion =
          !cfg.recoverDebugMode || (cfg.enable && (kernel.features.embeddedMhiAsyncRecovery or false));
        message = "SDX55 boot recovery requires the asynchronous embedded MHI recovery kernel.";
      }
      {
        assertion =
          !rc2Recovery
          || (
            (kernel.features.qcomPcieControllerRebind or false)
            && (kernel.features.sdx55ResetSequence or false)
            && (kernel.features.sdx55D3hotShutdown or false)
          );
        message = "RC2 recovery requires controller lifecycle support, the fixed reset sequence and D3hot kernel.";
      }
    ];

    system.build.embeddedSdx55Boot = supervisor;

    environment.etc."embedded-sdx55/image-manifest" = {
      text = manifest;
      mode = "0444";
    };

    boot.kernelModules = [
      "mhi_efs"
      "mhi_wwan_ctrl"
      "mhi_pci_generic"
      "mhi_net"
      "qrtr_mhi"
    ];
    boot.extraModprobeConfig = ''
      softdep mhi_pci_generic pre: mhi_efs mhi_wwan_ctrl
    '';

    services.udev.extraRules = lib.mkIf cfg.enable ''
      SUBSYSTEM=="wwan", KERNEL=="wwan*firehose*", ATTRS{vendor}=="0x17cb", ATTRS{device}=="0x0306", ATTRS{subsystem_vendor}=="0x17cb", ATTRS{subsystem_device}=="0x010c", SYMLINK+="embedded-sdx55-sahara", TAG+="systemd"${
        lib.optionalString (!operational) ", ENV{SYSTEMD_WANTS}+=\"embedded-sdx55-boot-transfer.service\""
      }
    '';

    systemd.services.embedded-sdx55-boot-transfer = lib.mkIf (cfg.enable && !operational) {
      description = "Manifest-bound embedded SDX55 Sahara boot transfer";
      # Firmware ownership survives stage-2 switches. A changed supervisor is
      # picked up on the next boot, not against an already running modem.
      restartIfChanged = false;
      wants = lib.optional cfg.recoverDebugMode "NetworkManager.service";
      after = [ "local-fs.target" ] ++ lib.optional cfg.recoverDebugMode "NetworkManager.service";
      serviceConfig = {
        Type = "oneshot";
        ExecCondition = [
          "/run/current-system/sw/bin/test -c /dev/embedded-sdx55-sahara"
          "/run/current-system/sw/bin/test -b /dev/disk/by-partlabel/mdmddr"
          "/run/current-system/sw/bin/test -b /dev/disk/by-partlabel/mdm1m9kefs1"
          "/run/current-system/sw/bin/test -b /dev/disk/by-partlabel/mdm1m9kefs2"
          "/run/current-system/sw/bin/test -b /dev/disk/by-partlabel/mdm1m9kefs3"
        ];
        ExecStart =
          if cfg.recoverDebugMode then
            "${supervisor}/bin/embedded-sdx55-boot${lib.optionalString rc2Recovery " --rc2-recovery"}"
          else
            "/run/current-system/sw/bin/mhi-sahara-readonly /dev/embedded-sdx55-sahara ${firmwareDirectory} ${manifestPath}";
        RemainAfterExit = true;
        Restart = "no";
        TimeoutStartSec = if cfg.recoverDebugMode then 300 else 120;
        RuntimeDirectory = lib.mkIf cfg.recoverDebugMode "embedded-sdx55-boot";
        RuntimeDirectoryMode = "0700";
        # Preserve the single-attempt record across unit restarts, until reboot.
        RuntimeDirectoryPreserve = lib.mkIf cfg.recoverDebugMode "yes";
        UMask = "0077";
        LimitCORE = 0;

        User = "root";
        Group = "root";
        CapabilityBoundingSet = if rc2Recovery then "CAP_SYS_ADMIN" else "";
        AmbientCapabilities = "";
        NoNewPrivileges = true;
        DevicePolicy = "closed";
        DeviceAllow = [
          # The port minor can change after reset. Only the validated Sahara
          # node is opened by the supervisor and manifest loader.
          (if cfg.recoverDebugMode then "char-wwan_port rw" else "/dev/embedded-sdx55-sahara rw")
          "/dev/disk/by-partlabel/mdmddr r"
          "/dev/disk/by-partlabel/mdm1m9kefs1 r"
          "/dev/disk/by-partlabel/mdm1m9kefs2 r"
          "/dev/disk/by-partlabel/mdm1m9kefs3 r"
        ];

        ProtectSystem = "strict";
        ProtectHome = true;
        ProtectKernelTunables = true;
        ProtectKernelModules = true;
        ProtectKernelLogs = true;
        ProtectControlGroups = true;
        PrivateTmp = true;
        PrivateNetwork = true;
        PrivateDevices = false;
        PrivateMounts = true;
        LockPersonality = true;
        MemoryDenyWriteExecute = true;
        RestrictRealtime = true;
        RestrictSUIDSGID = true;
        RestrictNamespaces = true;
        RestrictAddressFamilies = [ "AF_UNIX" ];
        ReadWritePaths =
          if rc2Recovery then
            [
              "/sys/bus/platform/drivers/qcom-pcie"
              "/sys/bus/platform/devices/sdx55-lifecycle/warm_reset_once"
              "/sys/bus/pci/drivers_autoprobe"
              "/sys/bus/pci/drivers_probe"
              # The controller persists while its PCI children are recreated;
              # bind-mounting the old endpoint would retain a stale sysfs inode.
              "/sys/devices/platform/soc@0/1c10000.pcie"
            ]
          else
            lib.optionals cfg.recoverDebugMode [ resetPath ];
        ReadOnlyPaths = [
          firmwareDirectory
          manifestPath
          "/sys/dev/block"
        ];
      };
    };
  };
}
