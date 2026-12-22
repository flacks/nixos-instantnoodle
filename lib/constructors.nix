{
  inputs,
  fingerprintUsers ? { },
  fingerprintPackages ? { },
}:
let
  mkOnePlus8FingerprintTransport =
    base:
    base.extendModules {
      modules = [
        (
          {
            config,
            lib,
            pkgs,
            ...
          }:
          {
            assertions = [
              {
                assertion =
                  config.mobile.oneplus8.encryptedRoot.enable
                  && (
                    config.mobile.oneplus8.keymasterUnlock.enable
                    == config.mobile.oneplus8.encryptedRoot.automaticUnlock
                  )
                  && (config.mobile.boot.stage-1.bootConfig.luksDevices.mobile-root.fallbackToPassword or false)
                  && config.fileSystems."/".device == "/dev/mapper/mobile-root"
                  && config.networking.hostName == base.config.networking.hostName;
                message = "OnePlus 8 fingerprint support must preserve the handset's identity, encrypted root, selected unlock provider and password fallback.";
              }
            ];
            mobile.boot.stage-1.kernel.package = lib.mkForce (
              import ../pkgs/oneplus8-fingerprint-illumination {
                inherit lib;
                kernel = import ../pkgs/qseecom-app-lifecycle {
                  kernel = base.config.mobile.boot.stage-1.kernel.package;
                  inherit lib;
                  python3 = pkgs.buildPackages.python3;
                };
              }
            );
          }
        )
      ];
    };

  mkOnePlus8Camera =
    base:
    mkOnePlus8FingerprintTransport (
      base.extendModules {
        modules = [
          ../system/mobile/oneplus8/camera.nix
          {
            mobile.oneplus8.camera.enable = true;
            mobile.oneplus8.camera.rearStream.enable = inputs.nixpkgs.lib.mkDefault true;
          }
        ];
      }
    );
  mkOnePlus8Autofocus =
    base: calibration:
    base.extendModules {
      modules = [
        {
          mobile.oneplus8.camera.rearFocus.enable = true;
          mobile.oneplus8.camera.autofocus.enable = true;
          mobile.oneplus8.camera.autofocus.calibration = calibration;
        }
      ];
    };
  mkOnePlus8CameraGpu =
    base:
    base.extendModules {
      modules = [ { mobile.oneplus8.camera.processing = "gpu"; } ];
    };
  mkOnePlus8VenusIova =
    base:
    if base.config.mobile.boot.stage-1.kernel.package.version == "7.3.7" then base else
    base.extendModules {
      modules = [
        ({ lib, ... }: {
          mobile.boot.stage-1.kernel.package = lib.mkOverride 40 (
            base.config.mobile.boot.stage-1.kernel.package.overrideAttrs (old: {
              postPatch = (old.postPatch or "") + ''
                patch -p1 --fuzz=0 < ${../pkgs/oneplus8-venus/reserve-low-iova.patch}
              '';
            })
          );
        })
      ];
    };
  mkOnePlus8VenusPower =
    base:
    if base.config.mobile.boot.stage-1.kernel.package.version == "7.3.7" then base else
    base.extendModules {
      modules = [
        ({ lib, ... }: {
          mobile.boot.stage-1.kernel.package = lib.mkOverride 35 (
            base.config.mobile.boot.stage-1.kernel.package.overrideAttrs (old: {
              postPatch = (old.postPatch or "") + ''
                patch -p1 --fuzz=0 < ${../pkgs/oneplus8-venus/sm8250-power-domains.patch}
                patch -p1 --fuzz=0 < ${../pkgs/oneplus8-venus/sm8250-clock-frequencies.patch}
              '';
            })
          );
        })
      ];
    };

  mkOnePlus8VenusRate =
    base:
    base.extendModules {
      modules = [
        ({ lib, ... }: {
          mobile.boot.stage-1.kernel.package = lib.mkOverride 30 (
            base.config.mobile.boot.stage-1.kernel.package.overrideAttrs (old: {
              postPatch = (old.postPatch or "") + ''
                patch -p1 --fuzz=0 < ${../pkgs/oneplus8-venus/reject-baseline-cabac.patch}
                patch -p1 --fuzz=0 < ${../pkgs/oneplus8-venus/use-configured-rate.patch}
              '';
            })
          );
        })
      ];
    };

  mkOnePlus8VenusRestart =
    base:
    base.extendModules {
      modules = [
        ({ lib, ... }: {
          mobile.boot.stage-1.kernel.package = lib.mkOverride 20 (
            base.config.mobile.boot.stage-1.kernel.package.overrideAttrs (old: {
              postPatch = (old.postPatch or "") + ''
                patch -p1 --fuzz=0 < ${../pkgs/oneplus8-venus/reset-encoder-state.patch}
              '';
            })
          );
        })
      ];
    };

  mkOnePlus8CameraHardwareEncoding =
    base:
    base.extendModules {
      modules = [ { mobile.oneplus8.camera.hardwareEncoding.enable = true; } ];
    };
  mkOnePlus8CameraLensShading =
    base: calibration:
    base.extendModules {
      modules = [
        {
          mobile.oneplus8.camera.lensShading = {
            enable = true;
            inherit calibration;
          };
        }
      ];
    };
  mkOnePlus8VoiceTrial =
    {
      base,
      autofocus,
      shading,
      # Retain the accepted exposure toolbar in every voice profile.
      exposure ? true,
      hostPCM ? false,
    }:
    let
      enabled = base.extendModules {
        modules = [
          {
            mobile.development.voiceAudio = true;
            mobile.development.voiceHostPCM = hostPCM;
            mobile.oneplus8.voicePCM.enable = hostPCM;
          }
        ];
      };
      camera = mkOnePlus8Camera enabled;
      authenticated = mkOnePlus8FingerprintUnlock camera;
      focused = mkOnePlus8Autofocus authenticated autofocus;
      gpu = mkOnePlus8CameraGpu focused;
      venus = mkOnePlus8VenusRestart (
        mkOnePlus8VenusRate (mkOnePlus8VenusPower (mkOnePlus8VenusIova gpu))
      );
      processed = mkOnePlus8CameraLensShading (mkOnePlus8CameraHardwareEncoding venus) shading;
      configured = if exposure then mkOnePlus8CameraExposure processed else processed;
    in
    configured.extendModules {
      modules = [
        (
          {
            config,
            lib,
            pkgs,
            options,
            ...
          }:
          let
            operational = config.hardware.embeddedSdx55.operationalRecovery.enable;
            voiceKernel = import ../pkgs/oneplus8-voice-kernel {
              inherit lib;
              kernel = configured.config.mobile.boot.stage-1.kernel.package;
            };
            retainedKernel =
              import
                "${inputs.mobile-nixos-oneplus8}/devices/families/sm8250-mainline/kernel/diagnostics/retained-controller"
                {
                  # Power-management additions normally run in the option's
                  # apply hook after this constructor. Apply that same
                  # deduplicating hook before checking the qualified baseline.
                  kernel = options.mobile.boot.stage-1.kernel.package.apply voiceKernel;
                  inherit lib;
                  inherit (pkgs) python3 buildPackages;
                };
            operationalKernel =
              import
                "${inputs.mobile-nixos-oneplus8}/devices/families/sm8250-mainline/kernel/recovery/retained-modem"
                {
                  kernel = retainedKernel;
                  inherit lib;
                  inherit (pkgs) python3 buildPackages;
                };
            # The child generation and the recovery lease are only present
            # after the retained modem kernel has been composed.
            discoveryKernel = operationalKernel.overrideAttrs (old: {
              postPatch = (old.postPatch or "") + ''
                patch -p1 --fuzz=0 < ${../system/mobile/linux-7.3/patches/qrtr-mhi-rediscover.patch}
                CC=${pkgs.buildPackages.stdenv.cc}/bin/cc ${pkgs.python3}/bin/python3 -B \
                  ${../system/mobile/linux-7.3/tests/qrtr-rediscover.py} net/qrtr/mhi.c
              '';
            });
          in
          {
            mobile.boot.stage-1.kernel.package = lib.mkOverride 10 (
              # Keep the kernel's override API for boot.kernelPackages.
              # callPackage would replace it with this wrapper's arguments.
              if !operational then
                voiceKernel
              else if operationalKernel.version == "7.3.7" then
                discoveryKernel
              else
                operationalKernel
            );
            # Buildable preparation only. Boot activation follows the
            # mailbox, firmware and transport lifecycle qualification.
            system.build.oneplus8VoiceModules = pkgs.callPackage ../pkgs/oneplus8-voice-calibration {
              kernel = config.mobile.boot.stage-1.kernel.package;
              operationalModem = operational;
              inherit (config.mobile.oneplus8.voiceRuntime) calibrationArchiveVersion;
            };
          }
        )
      ];
    };

  mkOnePlus8NativeVoice =
    base:
    base.extendModules {
      modules = [
        {
          mobile.oneplus8.voiceRuntime = {
            enable = true;
            prepareAtBoot = true;
          };
          mobile.oneplus8.ims.enable = true;
        }
      ];
    };

  mkOnePlus8CallRoutes =
    base:
    base.extendModules {
      modules = [ { mobile.oneplus8.voicePCM.routeExecutor.enable = true; } ];
    };

  mkOnePlus8OperationalModem =
    base:
    base.extendModules {
      modules = [
        ({ lib, ... }: {
          hardware.embeddedSdx55.operationalRecovery.enable = lib.mkDefault true;
        })
      ];
    };
  # Apply only after the complete normal modem/voice kernel is selected.
  # Host policy opts in after that handset's normal-binding sleep qualification.
  mkOnePlus8WifiSuspend =
    base:
    base.extendModules {
      modules = [
        ({ lib, pkgs, ... }: {
          mobile.boot.stage-1.kernel.package = lib.mkOverride 5 (
            import ../pkgs/oneplus8-wifi-suspend {
              kernel = base.config.mobile.boot.stage-1.kernel.package;
              inherit lib;
              inherit (pkgs) python3 buildPackages;
            }
          );
        })
      ];
    };
  mkOnePlus8CameraExposure =
    base:
    base.extendModules {
      modules = [ { mobile.oneplus8.camera.exposureControls.enable = true; } ];
    };
  mkOnePlus8FingerprintRuntime =
    base:
    base.extendModules {
      modules = [
        ../system/nixos/modules/services/oneplus8-fingerprint-development
        ({ pkgs, ... }: {
          module.services.oneplus8-fingerprint-development = {
            enable = true;
            clientPackage =
              fingerprintPackages.client or (pkgs.callPackage ../pkgs/oneplus8-fingerprint-client { });
          };
          module.services.qsee-supplicant.package =
            fingerprintPackages.supplicant or (pkgs.callPackage ../pkgs/qsee-supplicant { });
        })
      ];
    };

  mkOnePlus8FingerprintBackend =
    base:
    (mkOnePlus8FingerprintRuntime base).extendModules {
      modules = [
        {
          module.services.oneplus8-fingerprint-development.backend = {
            enable = true;
            users = fingerprintUsers;
          };
        }
      ];
    };

  mkOnePlus8FingerprintUnlock =
    base:
    (mkOnePlus8FingerprintBackend base).extendModules {
      modules = [
        { module.services.oneplus8-fingerprint-development.lockscreen.enable = true; }
      ];
    };

  mkEncryptedOnePlus8 =
    base:
    base.eval.extendModules {
      modules = [ { mobile.oneplus8.encryptedRoot.enable = true; } ];
    };

in
{
  inherit
    mkOnePlus8FingerprintTransport
    mkOnePlus8Camera
    mkOnePlus8Autofocus
    mkOnePlus8CameraGpu
    mkOnePlus8VenusIova
    mkOnePlus8VenusPower
    mkOnePlus8VenusRate
    mkOnePlus8VenusRestart
    mkOnePlus8CameraHardwareEncoding
    mkOnePlus8CameraLensShading
    mkOnePlus8VoiceTrial
    mkOnePlus8NativeVoice
    mkOnePlus8CallRoutes
    mkOnePlus8OperationalModem
    mkOnePlus8WifiSuspend
    mkOnePlus8CameraExposure
    mkOnePlus8FingerprintRuntime
    mkOnePlus8FingerprintBackend
    mkOnePlus8FingerprintUnlock
    mkEncryptedOnePlus8
    ;
}
