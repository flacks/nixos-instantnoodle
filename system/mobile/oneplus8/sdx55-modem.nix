{ firmwarePackage, runtimeFirmware }:

{
  config,
  lib,
  pkgs,
  ...
}:

let
  operational = config.hardware.embeddedSdx55.operationalRecovery.enable;
  runtime = pkgs.callPackage ../../../pkgs/sdx55-runtime { inherit runtimeFirmware; };
  promptRecovery =
    config.hardware.embeddedSdx55.bootTransfer.recoverDebugMode
    && config.hardware.embeddedSdx55.bootTransfer.recoveryMethod == "rc2-power-cycle";
  firmware =
    pkgs.runCommand "oneplus8-sdx55-firmware"
      {
        meta = {
          description = "Owner-extracted, non-EFS SDX55 firmware for OnePlus 8";
          license = lib.licenses.unfree;
          sourceProvenance = [ lib.sourceTypes.binaryFirmware ];
        };
      }
      ''
        mkdir -p "$out/lib/firmware"
        cp -a ${firmwarePackage}/lib/firmware/qcom "$out/lib/firmware/"
        install -m0444 ${firmwarePackage}/lib/firmware/${lib.escapeShellArg config.mobile.oneplus8.firmware.modemSetIdFile} \
          "$out/lib/firmware/.oneplus8-sdx55-set-id"

        test -f "$out/lib/firmware/qcom/sdx55m/sbl1.mbn"
        test -f "$out/lib/firmware/qcom/sdx55m/qdsp6sw.mbn"
        test -f "$out/lib/firmware/qcom/sdx55m/modemr.jsn"
        test "$(find "$out/lib/firmware/qcom/sdx55m" -maxdepth 1 -type f | wc -l)" -eq 15
      '';

  cellularModemmanager = pkgs.modemmanager.overrideAttrs (old: {
    patches = (old.patches or [ ]) ++ [
      ./patches/modemmanager-qcom-soc-mhi-net.patch
      ./patches/modemmanager-qcom-soc-mhi-multiplex.patch
      ./patches/modemmanager-qrtr-resume-rescan.patch
      ./patches/modemmanager-resume-authorization.patch
      ./patches/modemmanager-uim-startup-budget.patch
      ./patches/modemmanager-sms-ims-transport.patch
      ./patches/modemmanager-polkit-lifetime.patch
      ./patches/modemmanager-count-multiplexed-on-sleep.patch
      ./patches/modemmanager-discard-stale-udev-ports.patch
      ./patches/modemmanager-disable-unused-wds-reports.patch
    ] ++ lib.optional (old.version == "1.24.2") ./patches/modemmanager-netlink-completion-lifetime.patch;
    postInstallCheck = (old.postInstallCheck or "") + ''
      ${pkgs.python3}/bin/python ${../tests/modemmanager-uim-startup-budget.py} "$NIX_BUILD_TOP/$sourceRoot"
      ${pkgs.python3}/bin/python ${../tests/modemmanager-sms-ims.py} "$NIX_BUILD_TOP/$sourceRoot"
      ${pkgs.python3}/bin/python ${../tests/modemmanager-bearer-count.py} "$NIX_BUILD_TOP/$sourceRoot"
      ${pkgs.python3}/bin/python ${../tests/modemmanager-udev-stale-events.py} "$NIX_BUILD_TOP/$sourceRoot"
      ${pkgs.python3}/bin/python ${../tests/modemmanager-wds-reports.py} "$NIX_BUILD_TOP/$sourceRoot"
    '';
    # Both systemd and direct D-Bus activation must enter the same owner.
    # The manager itself is started only through a current generation's gate.
    postInstall =
      (old.postInstall or "")
      + lib.optionalString operational ''
        substituteInPlace "$out/share/dbus-1/system-services/org.freedesktop.ModemManager1.service" \
          --replace-fail 'SystemdService=dbus-org.freedesktop.ModemManager1.service' \
            'SystemdService=embedded-sdx55-operational.service' \
          --replace-fail "Exec=$out/sbin/ModemManager" 'Exec=${pkgs.coreutils}/bin/false'
      '';
  });
  modemmanager =
    if config.mobile.oneplus8.gnss.enable then
      pkgs.callPackage ../../../pkgs/modemmanager-gnss { modemmanager = cellularModemmanager; }
    else
      cellularModemmanager;
  networkmanager = pkgs.networkmanager.overrideAttrs (old: {
    patches = (old.patches or [ ]) ++ [
      ./patches/networkmanager-qcom-selected-initial-eps.patch
      ./patches/networkmanager-owned-bearer-disconnect.patch
      ./patches/networkmanager-owned-bearer-liveness.patch
    ];
    postInstallCheck = (old.postInstallCheck or "") + ''
      PKG_CONFIG_PATH="$dev/lib/pkgconfig:$PKG_CONFIG_PATH" \
        ${pkgs.python3}/bin/python ${../tests/networkmanager-initial-eps.py} "$NIX_BUILD_TOP/$sourceRoot"
      ${pkgs.python3}/bin/python ${../tests/networkmanager-owned-bearer.py} "$NIX_BUILD_TOP/$sourceRoot"
      ${pkgs.python3}/bin/python ${../tests/networkmanager-bearer-liveness.py} "$NIX_BUILD_TOP/$sourceRoot"
    '';
  });
in
{
  imports = [
    ../../machine/shared/embedded-sdx55-loader.nix
    ./gnss.nix
    ./operational-modem.nix
    {
      options.mobile.oneplus8.firmware.modemSetIdFile = lib.mkOption {
        type = lib.types.strMatching "[.]?[A-Za-z0-9][A-Za-z0-9._-]*";
        default = ".oneplus8-sdx55-set-id";
        description = "Set ID filename under lib/firmware in the owner-supplied modem package.";
      };
    }
  ];
  hardware.embeddedSdx55.bootTransfer = {
    enable = true;
    # October 7: a real mode-2 HELLO recovered through the stock board reset,
    # fresh firmware transfer and all runtime ACKs. Never use PCI bus reset.
    recoverDebugMode = if operational then lib.mkForce false else lib.mkDefault true;
    recoveryMethod = lib.mkDefault "rc2-power-cycle";
  };

  # Keep the boot owner's required kernel features shared across both phones.
  # The reset owner rejects active voice owners and any prior system suspend.
  mobile.development = lib.mkIf (promptRecovery || operational) {
    pcieControllerRebind = lib.mkDefault true;
    sdx55ResetSequence = lib.mkDefault true;
    sdx55D3hotShutdown = lib.mkDefault true;
  };

  environment.etc."embedded-sdx55/firmware".source = "${firmware}/lib/firmware/qcom/sdx55m";
  environment.etc."oneplus8-sdx55-firmware".source = "${firmware}/lib/firmware";
  hardware.firmware = [ firmware ];

  networking.modemmanager = {
    enable = true;
    package = modemmanager;
  };
  networking.networkmanager.package = networkmanager;
  boot.kernelModules = [ "rmnet" ];

  # Diagnostic only: build on demand, never load it or add it to the OS closure.
  system.build.oneplus8PcieWakeProbe = pkgs.callPackage ../../../pkgs/oneplus8-pcie-wake-probe {
    kernel = config.mobile.boot.stage-1.kernel.package;
  };

  # Preserve the successful harness timing for the first automated baseline.
  # Transfer acknowledgements are a candidate replacement, not yet a proven
  # indication that DMS online is safe.
  systemd.services.embedded-sdx55-runtime = {
    description = "Prepare embedded SDX55 runtime firmware";
    # Preparation belongs to the current modem firmware generation. An ordinary
    # configuration switch must not advertise a second runtime provider.
    restartIfChanged = false;
    wantedBy = [ "multi-user.target" ];
    requires = [
      "embedded-sdx55-boot-transfer.service"
    ]
    ++ lib.optional promptRecovery "embedded-sdx55-efs-service.service";
    after = [
      "local-fs.target"
      "embedded-sdx55-boot-transfer.service"
    ]
    ++ lib.optional promptRecovery "embedded-sdx55-efs-service.service";
    path = [
      pkgs.coreutils
      pkgs.systemd
    ];
    preStart = ''
      # An encrypted root may delay stage 2 by minutes. Bound this service's
      # readiness wait, rather than rejecting an otherwise healthy late boot.
      read -r uptime rest < /proc/uptime
      started="''${uptime%%.*}"
      while true; do
        read -r uptime rest < /proc/uptime
        seconds="''${uptime%%.*}"
        if (( seconds - started >= 120 )); then
          echo "Timed out waiting for SDX55 runtime prerequisites" >&2
          exit 1
        fi
        if ${lib.optionalString (!promptRecovery) "(( seconds >= 45 )) &&"}
           test -c /dev/embedded-sdx55-efs &&
           test -d /sys/class/net/mhi_hwip0 &&
           systemctl is-active --quiet embedded-sdx55-boot-transfer.service &&
           systemctl is-active --quiet embedded-sdx55-efs-service.service; then
          break
        fi
        sleep 1
      done
    '';
    serviceConfig = {
      Type = "simple";
      # The bounded worker exits successfully once its startup window ends.
      # Retain that completed preparation instead of replaying it on switches
      # or when ModemManager starts again after asynchronous discovery.
      RemainAfterExit = true;
      ExecStart = "${runtime}/bin/sdx55-runtime --serve-module";
      ExecStartPost =
        if promptRecovery then
          "${config.system.build.embeddedSdx55Boot}/bin/embedded-sdx55-boot --runtime-ready"
        else
          "${pkgs.coreutils}/bin/sleep 10";
      TimeoutStartSec = 130;
      RuntimeMaxSec = 135;
      Restart = "no";
      NoNewPrivileges = true;
      ProtectSystem = "strict";
      ProtectHome = true;
      LimitCORE = 0;
      MemorySwapMax = 0;
      ReadWritePaths = lib.optional promptRecovery "/run/embedded-sdx55-boot";
    };
  };

  systemd.services.embedded-sdx55-online = {
    description = "Bring the prepared embedded SDX55 online";
    # Stopping this prerequisite also stops ModemManager through Requires=.
    # A new boot helper path alone must not interrupt the current modem.
    restartIfChanged = false;
    wants = [ "embedded-sdx55-runtime.service" ];
    after = [ "embedded-sdx55-runtime.service" ];
    path = [
      pkgs.libqmi
      pkgs.systemd
      pkgs.gnugrep
      pkgs.coreutils
    ];
    script = ''
      systemctl is-active --quiet "''${EMBEDDED_SDX55_RUNTIME:-embedded-sdx55-runtime.service}"
      systemctl is-active --quiet "''${EMBEDDED_SDX55_EFS:-embedded-sdx55-efs-service.service}"
      # Firmware ACKs precede DMS client readiness on recovered modems. Retry
      # only the observed allocation error, never an operating-mode write.
      read_operating_mode() {
        local attempt reply status
        for attempt in 1 2 3; do
          if reply=$(timeout 10 qmicli -d qrtr://3 --dms-get-operating-mode 2>&1); then
            printf '%s\n' "$reply"
            return 0
          else
            status=$?
          fi
          if test "$attempt" -eq 3 ||
             [[ "$reply" != *"couldn't create client for the 'dms' service: QMI protocol error (3): 'Internal'"* ]]; then
            printf '%s\n' "$reply" >&2
            return "$status"
          fi
          echo "DMS allocation not ready; retrying read-only startup probe ($attempt/3)" >&2
          sleep 1
        done
      }
      # NetworkManager owns deliberate Cellular Off across boot. Initial
      # firmware loading does not authorize an unconditional radio enable.
      intent=${config.system.build.embeddedSdx55Boot}/bin/embedded-sdx55-boot
      if "$intent" --radio-intent; then
        requested=online
      else
        status=$?
        test "$status" -eq 3
        requested=low-power
      fi
      mode=$(read_operating_mode)
      if ! grep -q "Mode: '$requested'" <<< "$mode"; then
        # Recheck before the effect; a concurrent deliberate disable wins.
        if test "$requested" = online; then
          if "$intent" --radio-intent; then
            :
          else
            status=$?
            test "$status" -eq 3
            requested=low-power
          fi
        fi
        timeout 10 qmicli -d qrtr://3 --dms-set-operating-mode="$requested"
      fi
      timeout 10 qmicli -d qrtr://3 --dms-get-operating-mode | grep "Mode: '$requested'"
    '';
    serviceConfig = {
      Type = "oneshot";
      RemainAfterExit = true;
      TimeoutStartSec = 70;
      Restart = "no";
      NoNewPrivileges = true;
    };
  };

  # D-Bus activation must obey the same prerequisite as explicit startup.
  systemd.services.ModemManager = {
    requires = [ "embedded-sdx55-online.service" ];
    # The packaged unit Requires=polkit.service. NixOS restarts polkit when
    # system packages change, which otherwise stops the modem, IMS and voice
    # even for an unrelated app update. Keep startup ordering and authorization,
    # but let the Polkit D-Bus proxy reconnect without tearing down live calls.
    # This is patched in the packaged unit: systemd dependency directives cannot
    # be removed by an empty assignment in a drop-in.
    after = [ "embedded-sdx55-online.service" ];
    wantedBy = [ "multi-user.target" ];
    serviceConfig = {
      # Keep the embedded modem's objects and ports across sleep, then sync
      # their state on wake. The default full path removes those objects.
      # Use the upstream terse/sync path qualified by the RTC sleep checks.
      ExecStart = [
        ""
        "${modemmanager}/bin/ModemManager --test-quick-suspend-resume"
      ];
      # Keep the spawned qmi-proxy alive while ModemManager stops GNSS and
      # restores its AFW permission. Reap remaining helpers after the main exit.
      KillMode = "mixed";
    };
  };

  # ModemManager's qcom-soc plugin owns QRTR control. Group only the MHI
  # hardware data path with it; the direct MHI QMI/MBIM control channels do
  # not complete protocol setup on this embedded SDX55.
  services.udev.extraRules = ''
    ACTION!="add|change|move|bind", GOTO="mm_oneplus8_sdx55_end"
    # Permit this embedded endpoint to arm PME; Cellular intent still belongs
    # to NetworkManager and this does not enable automatic system suspend.
    SUBSYSTEM=="pci", ATTR{vendor}=="0x17cb", ATTR{device}=="0x0306", ATTR{subsystem_vendor}=="0x17cb", ATTR{subsystem_device}=="0x010c", TEST=="power/wakeup", ATTR{power/wakeup}="enabled"
    # RMNET links are virtual; match their lower MHI device before the PCI ancestry filter.
    SUBSYSTEM=="net", KERNEL=="qmapmux*", TEST=="lower_mhi_hwip0", ENV{ID_MM_CANDIDATE}="1", ENV{ID_MM_QCOM_SOC}="1", ENV{ID_MM_PHYSDEV_UID}="qcom-soc"
    SUBSYSTEMS=="pci", ATTRS{vendor}=="0x17cb", ATTRS{device}=="0x0306", ATTRS{subsystem_vendor}=="0x17cb", ATTRS{subsystem_device}=="0x010c", GOTO="mm_oneplus8_sdx55"
    GOTO="mm_oneplus8_sdx55_end"

    LABEL="mm_oneplus8_sdx55"
    ACTION=="add", SUBSYSTEM=="misc", KERNEL=="mhi_efs", SYMLINK+="embedded-sdx55-efs", TAG+="systemd"${
      lib.optionalString (!operational) ", ENV{SYSTEMD_WANTS}+=\"embedded-sdx55-efs-service.service\""
    }
    SUBSYSTEM=="net", KERNEL=="mhi_hwip0", DRIVERS=="mhi_net", ENV{ID_MM_CANDIDATE}="1", ENV{ID_MM_QCOM_SOC}="1", ENV{ID_MM_PHYSDEV_UID}="qcom-soc"
    SUBSYSTEM=="net", KERNEL=="mhi_swip0", DRIVERS=="mhi_net", ENV{ID_MM_PHYSDEV_UID}="qcom-soc", ENV{ID_MM_PORT_IGNORE}="1"
    SUBSYSTEM=="wwan", KERNEL=="wwan0*", ENV{ID_MM_PHYSDEV_UID}="qcom-soc", ENV{ID_MM_PORT_IGNORE}="1"

    LABEL="mm_oneplus8_sdx55_end"
  '';

  environment.systemPackages = [
    runtime
    modemmanager
    pkgs.libmbim
    pkgs.libqmi
    pkgs.qrtr
  ];

  # The modem emits later EFS exchanges; exiting after a comparison mismatch
  # leaves them unserviced and triggers remotefs_sahara.c:850. Serve exchanges
  # continuously with read-only partitions and never publish an equality or
  # persistence marker for mismatching snapshots.
  systemd.services.embedded-sdx55-efs-service = {
    description = "Service embedded SDX55 EFS exchanges without partition writes";
    # DeviceAllow is resolved when systemd installs the device filter. Order
    # against the real character device and grant that node, rather than a
    # udev alias whose publication can race service startup.
    requires = [ "dev-mhi_efs.device" ];
    after = [
      "local-fs.target"
      "dev-mhi_efs.device"
    ];
    serviceConfig = {
      Type = "simple";
      ExecCondition = [
        "/run/current-system/sw/bin/test -c /dev/embedded-sdx55-efs"
        "/run/current-system/sw/bin/test -b /dev/disk/by-partlabel/mdm1m9kefs1"
        "/run/current-system/sw/bin/test -b /dev/disk/by-partlabel/mdm1m9kefs2"
        "/run/current-system/sw/bin/test -b /dev/disk/by-partlabel/mdm1m9kefs3"
      ];
      ExecStart = "/run/current-system/sw/bin/mhi-efs-verify --serve-readonly";
      RuntimeDirectory = "embedded-sdx55";
      RuntimeDirectoryMode = "0700";
      Restart = "no";
      UMask = "0077";

      User = "root";
      Group = "root";
      CapabilityBoundingSet = "";
      AmbientCapabilities = "";
      NoNewPrivileges = true;
      DevicePolicy = "closed";
      DeviceAllow = [
        "/dev/mhi_efs rw"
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
      LimitCORE = 0;
      MemorySwapMax = 0;
      RestrictRealtime = true;
      RestrictSUIDSGID = true;
      RestrictNamespaces = true;
      RestrictAddressFamilies = [ "AF_UNIX" ];
      ReadOnlyPaths = [
        "/run/udev/data"
        "/sys/dev/block"
      ];
      ReadWritePaths = [ "/run/embedded-sdx55" ];
    };
  };
}
