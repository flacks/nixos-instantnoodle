{
  config,
  lib,
  pkgs,
  ...
}:

let
  release = import ./linux-7.3 {
    version = config.mobile.development.sm8250KernelVersion or "7.1.9";
    inherit lib;
    inherit (pkgs) buildPackages;
  };
  chargingKernel =
    kernel:
    if
      (config.mobile.hardware.charging.oneplus8HigherCurrent or false)
      || (kernel.features.qcomSmbxBootInputRequest or false)
    then
      import ./oneplus8/charging-kernel.nix {
        inherit kernel lib;
        higherCurrent = config.mobile.hardware.charging.oneplus8HigherCurrent or false;
        higherInputCurrent = config.mobile.hardware.charging.oneplus8InputCurrentCeiling or 1800000;
        bootInputCurrent = config.mobile.hardware.charging.oneplus8BootInputCurrent or 900000;
      }
    else
      kernel;
  geniIrqGuard =
    config.mobile.development.geniSerialSuspendIrqGuard
    || config.mobile.development.geniSerialSystemSleep;
  q6afeVoteTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/q6afe-clock-votes.py
      ./tests/q6afe-clock-votes.c
    ];
  };
  lpassClockTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/lpass-idle-clocks.py
      ./tests/lpass-idle-clocks.c
      ./tests/lpass-pinctrl-clocks.py
      ./tests/lpass-pinctrl-clocks.c
    ];
  };
  camccTests = release.fixtures ./linux-7.3/tests/camcc.patch (lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/camcc-runtime.py
      ./tests/camcc-runtime.c
    ];
  });
  cpuMemoryTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/cpu-memory-votes.py
      ./tests/cpu-memory-votes.c
    ];
  };
  gmuSupplierTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/gmu-supplier-sync.py
      ./tests/gmu-supplier-sync.c
    ];
  };
  dsiPhySleepTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/dsi-phy-sleep.py
      ./tests/dsi-phy-sleep.c
    ];
  };
  ufsClockTests = release.fixtures ./linux-7.3/tests/ufs-clock.patch (lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/ufs-clock-order.py
      ./tests/ufs-clock-order.c
    ];
  });
  ufsLaneClockTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/ufs-lane-clocks.py
      ./tests/ufs-lane-clocks.c
    ];
  };
  framebufferTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/msm-framebuffer.py
      ./tests/msm-framebuffer.c
      ./tests/msm-writeback.c
    ];
  };
  mhiRecoveryTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/mhi-pci-recovery.py
      ./tests/mhi-pci-recovery.c
      ./tests/mhi-pci-resume.py
      ./tests/mhi-pci-resume.c
      ./tests/mhi-state-read.py
      ./tests/mhi-state-read.c
    ];
  };
  qrtrResumeTests = release.fixtures ./linux-7.3/tests/qrtr-resume.patch (lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/qrtr-mhi-resume.py
      ./tests/qrtr-mhi-resume.c
    ];
  });
  mbiWakeTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/gic-mbi-wake.py
      ./tests/gic-mbi-wake.c
    ];
  };
  mhiResumeWakeTests = release.fixtures ./linux-7.3/tests/mhi-resume-wake.patch (lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/mhi-resume-wake.py
      ./tests/mhi-resume-wake.c
    ];
  });
  mhiFastTests = release.fixtures ./linux-7.3/tests/mhi-fast.patch (lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/mhi-fast-link-on.py
      ./tests/mhi-fast-link-on.c
      ./tests/mhi-fast-wake.py
      ./tests/mhi-fast-wake.c
      ./tests/mhi-fast-pci.py
      ./tests/mhi-fast-pci.c
      ./tests/mhi-fast-qrtr.c
      ./tests/mhi-fast-tx.py
      ./tests/mhi-fast-tx.c
      ./tests/qcom-pcie-fast-sleep.py
      ./tests/qcom-pcie-fast-sleep.c
    ];
  });
  pcieLifecycleTests = release.fixtures ./linux-7.3/tests/pcie-lifecycle.patch (lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/qcom-pcie-lifecycle.py
      ./tests/qcom-pcie-lifecycle.c
    ];
  });
  mhiShutdownTests = release.fixtures ./linux-7.3/tests/mhi-shutdown.patch (lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/mhi-pci-shutdown.py
      ./tests/mhi-pci-shutdown.c
    ];
  });
  geniSuspendTests = release.fixtures ./linux-7.3/tests/geni-suspend.patch (lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/geni-suspend-irq.py
      ./tests/geni-suspend-irq.c
    ];
  });
  modemResetTests = lib.fileset.toSource {
    root = ./tests;
    fileset = lib.fileset.unions [
      ./tests/sdx55-reset-sequence.py
      ./tests/sdx55-reset-sequence.c
    ];
  };
in
{
  options.mobile.development.pcieControllerRebind = lib.mkEnableOption "controlled Qualcomm PCI controller removal and reprobe";
  options.mobile.development.sdx55ResetSequence = lib.mkEnableOption "single-use embedded modem status and warm-reset sequencing";

  options.mobile.development.sdx55D3hotShutdown = lib.mkEnableOption "embedded SDX55 D3hot before PCI link removal";
  options.mobile.development.sdx55ResumeWakeVote = lib.mkEnableOption "experimental embedded SDX55 device-wake hold during M3 exit";
  options.mobile.development.sdx55FastLinkOn = lib.mkEnableOption "experimental host-owned SDX55 fast system sleep with PCI D0 retained";
  options.mobile.development.geniSerialSuspendIrqGuard = lib.mkEnableOption "experimental GENI UART interrupt guard during system suspend";
  options.mobile.development.geniSerialSystemSleep = lib.mkEnableOption "experimental GENI UART resource release during system sleep (includes the IRQ guard)";
  options.mobile.development.lpassIdleVotes = lib.mkEnableOption "experimental LPASS runtime clock-vote balancing";
  options.mobile.development.camccRuntimeIdle = lib.mkEnableOption "experimental SM8250 camera clock-controller runtime PM";
  options.mobile.development.dsiPhySleepClockRelease = lib.mkEnableOption "experimental DSI PHY interface clock release during system sleep";
  options.mobile.development.cpuMemoryActiveOnly = lib.mkEnableOption "experimental SM8250 CPU memory bandwidth release during sleep";
  options.mobile.development.gmuSupplierSync = lib.mkEnableOption "experimental GMU driver binding and power-domain supplier handoff";
  options.mobile.development.q6afeClockVoteTransactions = lib.mkEnableOption "experimental Q6AFE clock-vote reply handling";

  # Apply the same fixes to normal images and extended diagnostic kernels.
  # Extensions may inherit an already transformed package, so deduplicate.
  options.mobile.boot.stage-1.kernel.package = lib.mkOption {
    apply =
      kernel:
      if kernel == null then
        null
      else
        (chargingKernel kernel).overrideAttrs (old: {
          passthru = (old.passthru or { }) // {
            features = (old.passthru.features or { }) // {
              embeddedMhiAsyncRecovery = true;
              embeddedMhiResumePolling = true;
              mhiResumeRegisterValidity = true;
              qcomPcieResumeDiagnostics = true;
              qrtrMhiResumeLifecycle = true;
              gicMbiWakeForwarding = true;
              sm8250Mi2sClockShutdown = true;
              qcomPcieControllerRebind = config.mobile.development.pcieControllerRebind;
              sdx55ResetSequence = config.mobile.development.sdx55ResetSequence;
              sdx55D3hotShutdown = config.mobile.development.sdx55D3hotShutdown;
              sdx55ResumeWakeVote = config.mobile.development.sdx55ResumeWakeVote;
              sdx55FastLinkOn = config.mobile.development.sdx55FastLinkOn;
              geniSerialSuspendIrqGuard = geniIrqGuard;
              geniSerialSystemSleep = config.mobile.development.geniSerialSystemSleep;
              lpassIdleVotes = config.mobile.development.lpassIdleVotes;
              camccRuntimeIdle = config.mobile.development.camccRuntimeIdle;
              dsiPhySleepClockRelease = config.mobile.development.dsiPhySleepClockRelease;
              cpuMemoryActiveOnly = config.mobile.development.cpuMemoryActiveOnly;
              gmuSupplierSync = config.mobile.development.gmuSupplierSync;
              q6afeClockVoteTransactions = config.mobile.development.q6afeClockVoteTransactions;
            };
          };
          patches = lib.unique (
            (old.patches or [ ])
            ++ release.patches ([
              ./patches/sm8250-display-handoff-recovery.patch
              ./patches/qcom-smp2p-reset-only-on-restart.patch
              ./patches/ufs-clock-query-order.patch
              ./patches/ufs-qcom-lane-clock-balance.patch
              ./patches/msm-framebuffer-pin-lifetime.patch
              ./patches/dpu-writeback-prepare-errors.patch
              ./patches/mhi-embedded-recovery-power-up.patch
              ./patches/mhi-embedded-resume-polling.patch
              ./patches/qrtr-mhi-resume-lifecycle.patch
              ./patches/gic-v3-mbi-wake-forwarding.patch
              ./patches/sm8250-mi2s-clock-shutdown.patch
            ]
            ++ lib.optional release.stable ./linux-7.3/patches/qrtr-mhi-sdx55-addressed-hello.patch
            ++ lib.optionals config.mobile.oneplus8.touchWake.enable [
              ./patches/instantnoodle-touch-interrupt-polarity.patch
              ../../pkgs/oneplus8-tap-wake/gesture-mode.patch
              ../../pkgs/oneplus8-tap-wake/runtime-pm.patch
              ../../pkgs/oneplus8-tap-wake/system-resume-order.patch
            ]
            ++ lib.optional config.mobile.development.pcieControllerRebind ./patches/qcom-pcie-controller-lifecycle.patch
            ++ lib.optional config.mobile.development.sdx55ResetSequence ./patches/sdx55-reset-sequence-diagnostic.patch
            ++ lib.optional config.mobile.development.sdx55D3hotShutdown ./patches/mhi-embedded-d3hot-shutdown.patch
            ++ lib.optional config.mobile.development.sdx55ResumeWakeVote ./patches/mhi-embedded-resume-wake-vote.patch
            ++ lib.optional geniIrqGuard ./patches/geni-serial-suspend-irq.patch
            ++ lib.optional config.mobile.development.geniSerialSystemSleep ./patches/geni-serial-system-sleep.patch
            ++ [
              ./patches/mhi-resume-register-validity.patch
              ./patches/qcom-pcie-resume-diagnostics.patch
            ]
            ++ lib.optional config.mobile.development.sdx55FastLinkOn ./patches/mhi-sdx55-fast-link-on.patch
            ++ lib.optional config.mobile.development.lpassIdleVotes ./patches/lpass-idle-votes.patch
            ++ lib.optional config.mobile.development.camccRuntimeIdle ./patches/camcc-sm8250-runtime-pm.patch
            ++ lib.optional config.mobile.development.dsiPhySleepClockRelease ./patches/dsi-phy-sleep-clock.patch
            ++ lib.optional config.mobile.development.cpuMemoryActiveOnly ./patches/sm8250-cpu-memory-active-only.patch
            ++ lib.optionals config.mobile.development.gmuSupplierSync [
              ./patches/gmu-supplier-sync/0001-cxpd-stateless.patch
              ./patches/gmu-supplier-sync/0002-standalone-policy.patch
              ./patches/gmu-supplier-sync/0003-adreno-remove.patch
              ./patches/gmu-supplier-sync/0004-standalone-components.patch
              ./patches/gmu-supplier-sync/0005-gmu-components.patch
              ./patches/gmu-supplier-sync/0006-bound-owner-context.patch
              ./patches/gmu-supplier-sync/0007-quiesce-before-gmu-unbind.patch
              ./patches/gmu-supplier-sync/0008-preserve-early-gmu-lock.patch
            ]
            ++ lib.optional (
              config.mobile.development.q6afeClockVoteTransactions || config.mobile.development.lpassIdleVotes
            ) ./patches/q6afe-clock-vote-transactions.patch)
          );
          nativeBuildInputs = lib.unique (
            (old.nativeBuildInputs or [ ])
            ++ [ pkgs.python3 ]
            ++ lib.optional config.mobile.development.cpuMemoryActiveOnly pkgs.dtc
          );
          postPatch =
            (
              if config.mobile.development.sdx55FastLinkOn then
                # extendModules can inherit the already-added legacy fixture.
                # Its replacement covers all legacy cases plus fast retention.
                lib.replaceStrings
                  [ "${qrtrResumeTests}/qrtr-mhi-resume.py ." ]
                  [ "${mhiFastTests}/mhi-fast-link-on.py ." ]
                  (old.postPatch or "")
              else
                old.postPatch or ""
            )
            +
              lib.optionalString
                (config.mobile.oneplus8.touchWake.enable && !(lib.hasInfix "test-driver.py" (old.postPatch or "")))
                ''
                  printf '%s\n' 'CFLAGS_s6sy761.o += -Werror' >> drivers/input/touchscreen/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${../../pkgs/oneplus8-tap-wake/test-driver.py} drivers/input/touchscreen/s6sy761.c
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${../../pkgs/oneplus8-tap-wake/test-pm.py} drivers/input/touchscreen/s6sy761.c \
                    ${../../pkgs/oneplus8-tap-wake/test-driver.py}
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${if release.stable then ./linux-7.3/tests/test-system-resume.py else ../../pkgs/oneplus8-tap-wake/test-system-resume.py} \
                    drivers/input/touchscreen/s6sy761.c \
                    ${../../pkgs/oneplus8-tap-wake/test-driver.py}
                ''
            + lib.optionalString (!(lib.hasInfix "CFLAGS_smp2p.o" (old.postPatch or ""))) ''
              printf '%s\n' 'CFLAGS_smp2p.o += -Werror' >> drivers/soc/qcom/Makefile
            ''
            + lib.optionalString (release.stable && !(lib.hasInfix "qrtr-mhi-discovery.py" (old.postPatch or ""))) ''
              CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                ${./linux-7.3/tests/qrtr-mhi-discovery.py} net/qrtr/mhi.c
            ''
            + lib.optionalString (!(lib.hasInfix "sm8250-mi2s-clock-shutdown.py" (old.postPatch or ""))) ''
              printf '%s\n' 'CFLAGS_sm8250.o += -Werror' >> sound/soc/qcom/Makefile
              CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                ${if release.stable then ./linux-7.3/tests/sm8250-mi2s-clock-shutdown.py else ./tests/sm8250-mi2s-clock-shutdown.py} sound/soc/qcom/sm8250.c
            ''
            +
              lib.optionalString
                (
                  config.mobile.development.gmuSupplierSync
                  && !(lib.hasInfix "gmu-supplier-sync.py" (old.postPatch or ""))
                )
                ''
                  printf '%s\n' 'CFLAGS_adreno/a6xx_gmu.o += -Werror' \
                    'CFLAGS_adreno/a6xx_gpu.o += -Werror' \
                    'CFLAGS_adreno/adreno_device.o += -Werror' >> drivers/gpu/drm/msm/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${gmuSupplierTests}/gmu-supplier-sync.py .
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.cpuMemoryActiveOnly
                  && !(lib.hasInfix "cpu-memory-votes.py" (old.postPatch or ""))
                )
                ''
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${cpuMemoryTests}/cpu-memory-votes.py .
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.camccRuntimeIdle
                  && !(lib.hasInfix "camcc-runtime.py" (old.postPatch or ""))
                )
                ''
                  printf '%s\n' 'CFLAGS_camcc-sm8250.o += -Werror' >> drivers/clk/qcom/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${camccTests}/camcc-runtime.py .
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.dsiPhySleepClockRelease
                  && !(lib.hasInfix "dsi-phy-sleep.py" (old.postPatch or ""))
                )
                ''
                  printf '%s\n' 'CFLAGS_dsi/phy/dsi_phy.o += -Werror' >> drivers/gpu/drm/msm/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${dsiPhySleepTests}/dsi-phy-sleep.py .
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.lpassIdleVotes
                  && !(lib.hasInfix "lpass-idle-clocks.py" (old.postPatch or ""))
                )
                ''
                  printf '%s\n' 'CFLAGS_lpass-rx-macro.o += -Werror' \
                    'CFLAGS_lpass-tx-macro.o += -Werror' 'CFLAGS_lpass-va-macro.o += -Werror' \
                    >> sound/soc/codecs/Makefile
                  printf '%s\n' 'CFLAGS_pinctrl-lpass-lpi.o += -Werror' \
                    'CFLAGS_pinctrl-sm8250-lpass-lpi.o += -Werror' >> drivers/pinctrl/qcom/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${lpassClockTests}/lpass-idle-clocks.py .
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${lpassClockTests}/lpass-pinctrl-clocks.py .
                ''
            +
              lib.optionalString
                (
                  (config.mobile.development.q6afeClockVoteTransactions || config.mobile.development.lpassIdleVotes)
                  && !(lib.hasInfix "q6afe-clock-votes.py" (old.postPatch or ""))
                )
                ''
                  printf '%s\n' 'CFLAGS_q6afe.o += -Werror' >> sound/soc/qcom/qdsp6/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${q6afeVoteTests}/q6afe-clock-votes.py .
                ''
            + lib.optionalString (!(lib.hasInfix "CFLAGS_ufshcd.o" (old.postPatch or ""))) ''
              printf '%s\n' 'CFLAGS_ufshcd.o += -Werror' >> drivers/ufs/core/Makefile
              CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                ${ufsClockTests}/ufs-clock-order.py .
            ''
            + lib.optionalString (!(lib.hasInfix "ufs-lane-clocks.py" (old.postPatch or ""))) ''
              printf '%s\n' 'CFLAGS_ufs-qcom.o += -Werror' >> drivers/ufs/host/Makefile
              CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                ${ufsLaneClockTests}/ufs-lane-clocks.py .
            ''
            + lib.optionalString (!(lib.hasInfix "CFLAGS_msm_fb.o" (old.postPatch or ""))) ''
              printf '%s\n' 'CFLAGS_msm_fb.o += -Werror' >> drivers/gpu/drm/msm/Makefile
              printf '%s\n' 'CFLAGS_disp/dpu1/dpu_encoder.o += -Werror' \
                'CFLAGS_disp/dpu1/dpu_encoder_phys_wb.o += -Werror' \
                'CFLAGS_disp/dpu1/dpu_writeback.o += -Werror' >> drivers/gpu/drm/msm/Makefile
              CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                ${framebufferTests}/msm-framebuffer.py .
            ''
            + lib.optionalString (!(lib.hasInfix "CFLAGS_pci_generic.o" (old.postPatch or ""))) ''
              printf '%s\n' 'CFLAGS_pci_generic.o += -Werror' >> drivers/bus/mhi/host/Makefile
              CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                ${mhiRecoveryTests}/mhi-pci-recovery.py .
            ''
            + lib.optionalString (!(lib.hasInfix "mhi-pci-resume.py" (old.postPatch or ""))) ''
              CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                ${mhiRecoveryTests}/mhi-pci-resume.py .
            ''
            + lib.optionalString (!(lib.hasInfix "mhi-state-read.py" (old.postPatch or ""))) ''
              printf '%s\n' 'CFLAGS_main.o += -Werror' 'CFLAGS_pm.o += -Werror' \
                >> drivers/bus/mhi/host/Makefile
              printf '%s\n' 'CFLAGS_pcie-qcom.o += -Werror' >> drivers/pci/controller/dwc/Makefile
              CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                ${mhiRecoveryTests}/mhi-state-read.py .
            ''
            +
              lib.optionalString
                (
                  !config.mobile.development.sdx55FastLinkOn
                  && !(lib.hasInfix "qrtr-mhi-resume.py" (old.postPatch or ""))
                )
                ''
                  printf '%s\n' 'CFLAGS_mhi.o += -Werror' >> net/qrtr/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${qrtrResumeTests}/qrtr-mhi-resume.py .
                ''
            + lib.optionalString (!(lib.hasInfix "gic-mbi-wake.py" (old.postPatch or ""))) ''
              printf '%s\n' 'CFLAGS_irq-gic-v3-mbi.o += -Werror' >> drivers/irqchip/Makefile
              CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                ${mbiWakeTests}/gic-mbi-wake.py .
            ''
            +
              lib.optionalString (geniIrqGuard && !(lib.hasInfix "geni-suspend-irq.py" (old.postPatch or "")))
                ''
                  printf '%s\n' 'CFLAGS_qcom_geni_serial.o += -Werror' >> drivers/tty/serial/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${geniSuspendTests}/geni-suspend-irq.py .
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.geniSerialSystemSleep
                  && !(lib.hasInfix "geni-suspend-irq.py . --system-sleep" (old.postPatch or ""))
                )
                ''
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${geniSuspendTests}/geni-suspend-irq.py . --system-sleep
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.sdx55FastLinkOn
                  && !(lib.hasInfix "mhi-fast-link-on.py" (old.postPatch or ""))
                )
                ''
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${mhiFastTests}/mhi-fast-link-on.py .
                  printf '%s\n' 'CFLAGS_mhi.o += -Werror' >> net/qrtr/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${mhiFastTests}/mhi-fast-wake.py .
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${mhiFastTests}/mhi-fast-pci.py .
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${mhiFastTests}/mhi-fast-tx.py .
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${mhiFastTests}/qcom-pcie-fast-sleep.py .
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.sdx55ResumeWakeVote
                  && !(lib.hasInfix "mhi-resume-wake.py" (old.postPatch or ""))
                )
                ''
                  printf '%s\n' 'CFLAGS_pm.o += -Werror' >> drivers/bus/mhi/host/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${mhiResumeWakeTests}/mhi-resume-wake.py .
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.sdx55D3hotShutdown
                  && !(lib.hasInfix "mhi-pci-shutdown.py" (old.postPatch or ""))
                )
                ''
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${mhiShutdownTests}/mhi-pci-shutdown.py .
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.pcieControllerRebind
                  && !(lib.hasInfix "CFLAGS_pcie-qcom.o" (old.postPatch or ""))
                )
                ''
                  printf '%s\n' 'CFLAGS_pcie-qcom.o += -Werror' >> drivers/pci/controller/dwc/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${pcieLifecycleTests}/qcom-pcie-lifecycle.py .
                ''
            +
              lib.optionalString
                (
                  config.mobile.development.sdx55ResetSequence
                  && !(lib.hasInfix "CFLAGS_instantnoodle-sdx55-lifecycle.o" (old.postPatch or ""))
                )
                ''
                  printf '%s\n' 'CFLAGS_instantnoodle-sdx55-lifecycle.o += -Werror' >> drivers/soc/qcom/Makefile
                  CC=${pkgs.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 \
                    ${modemResetTests}/sdx55-reset-sequence.py .
                '';
        });
  };
}
