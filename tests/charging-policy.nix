{ pkgs, base }:
let
  configure =
    extra:
    base.eval.extendModules {
      modules = [
        {
          mobile.oneplus8.charging.enable = true;
          mobile.oneplus8.batterySafety = {
            watchdogAFP = true;
            holdBalance = true;
            sleepMonitor = true;
          };
        }
        extra
      ];
    };
  higher =
    (configure (
      { lib, ... }: {
        mobile.oneplus8.charging.applyDuringBoot = lib.mkDefault bootSupported;
      }
    )).config;
  standard = (configure { mobile.oneplus8.charging.mode = "standard"; }).config;
  threeAmp = (configure { mobile.oneplus8.charging.maximumInputCurrent = 3000000; }).config;
  unrelated = (configure { networking.domain = "charging-test.invalid"; }).config;
  renamedHost = (configure ({ lib, ... }: {
    networking.hostName = lib.mkOverride 40 "${base.config.networking.hostName}-renamed";
  })).config;
  changedKernel =
    (configure (
      { lib, ... }: {
        mobile.boot.stage-1.kernel.package = lib.mkForce (
          higher.mobile.boot.stage-1.kernel.package.overrideAttrs (old: {
            pname = old.pname + "-identity-fixture";
          })
        );
      }
    )).config;
  unprotected =
    (base.eval.extendModules {
      modules = [ { mobile.oneplus8.charging.enable = true; } ];
    }).config;
  service = "oneplus8-charging-policy";
  text = c: c.systemd.units."${service}.service".text;
  failed =
    c:
    builtins.filter (a: !a.assertion && pkgs.lib.hasPrefix "OnePlus 8 charging" a.message) c.assertions;
  protectedMode = {
    mobile.oneplus8.charging.enable = true;
    mobile.oneplus8.charging.applyDuringBoot = bootSupported;
    mobile.oneplus8.batterySafety = {
      watchdogAFP = true;
      holdBalance = true;
      sleepMonitor = true;
    };
  };
  # Exercise the real voice adapter and the captured-kernel/apply ordering used
  # by mkOnePlus8VoiceTrial, without unrelated camera calibration fixtures.
  voice =
    initial:
    let
      beforeVoice = base.eval.extendModules {
        modules = initial ++ [
          {
            mobile.development.voiceAudio = true;
            mobile.development.voiceHostPCM = true;
          }
        ];
      };
    in
    beforeVoice.extendModules {
      modules = [
        ({ lib, options, ... }: {
          mobile.boot.stage-1.kernel.package = lib.mkOverride 10 (
            options.mobile.boot.stage-1.kernel.package.apply (
              import ../pkgs/oneplus8-voice-kernel {
                inherit lib;
                kernel = beforeVoice.config.mobile.boot.stage-1.kernel.package;
              }
            )
          );
        })
      ];
    };
  lateVoice = (voice [ ]).extendModules { modules = [ protectedMode ]; };
  earlyVoice = voice [ protectedMode ];
  bootSupported =
    base.config.mobile.boot.stage-1.kernel.package.features.qcomSmbxBootInputRequest or false;
  stage2Only = (configure { mobile.oneplus8.charging.applyDuringBoot = false; }).config;
  lateStandard = earlyVoice.extendModules {
    modules = [ ({ lib, ... }: { mobile.oneplus8.charging.mode = lib.mkForce "standard"; }) ];
  };
  lateDisabled = earlyVoice.extendModules {
    modules = [ ({ lib, ... }: { mobile.oneplus8.charging.enable = lib.mkForce false; }) ];
  };
  higherKernel = lateVoice.config.mobile.boot.stage-1.kernel.package;
  repeatedKernel = import ../system/mobile/oneplus8/charging-kernel.nix {
    kernel = higherKernel;
    lib = pkgs.lib;
    higherCurrent = true;
    bootInputCurrent = 1800000;
  };
  lateThree = earlyVoice.extendModules {
    modules = [ { mobile.oneplus8.charging.maximumInputCurrent = 3000000; } ];
  };
  backToNormal = lateThree.extendModules {
    modules = [
      ({ lib, ... }: { mobile.oneplus8.charging.maximumInputCurrent = lib.mkForce 1800000; })
    ];
  };
  threeKernel = lateThree.config.mobile.boot.stage-1.kernel.package;
  repeatedThreeKernel = import ../system/mobile/oneplus8/charging-kernel.nix {
    kernel = threeKernel;
    lib = pkgs.lib;
    higherCurrent = true;
    higherInputCurrent = 3000000;
    bootInputCurrent = 1800000;
  };
  input3APatchCount =
    kernel:
    builtins.length (
      builtins.filter (
        p: baseNameOf (toString p) == "0112-arm64-dts-qcom-instantnoodle-3a-input-profile.patch"
      ) kernel.patches
    );
  bootPatchCount =
    evaluation:
    builtins.length (
      builtins.filter (
        p: baseNameOf (toString p) == "0109-arm64-dts-qcom-instantnoodle-boot-higher-request.patch"
      ) evaluation.config.mobile.boot.stage-1.kernel.package.patches
    );
  patchCount =
    configuration:
    builtins.length (
      builtins.filter (
        p: baseNameOf (toString p) == "0107-arm64-dts-qcom-instantnoodle-higher-current-opt-in.patch"
      ) configuration.config.mobile.boot.stage-1.kernel.package.patches
    );
in
{
  charging-input-profile-contract =
    if !(base.config.mobile.boot.stage-1.kernel.package.features.qcomSmbxInput3A or false) then
      assert failed threeAmp != [ ];
      pkgs.writeText "oneplus8-charging-input-profile.json" "The unqualified 3 A profile is refused on older Mobile sources."
    else
      assert higher.mobile.oneplus8.charging.maximumInputCurrent == 1800000;
      assert higher.mobile.hardware.charging.oneplus8InputCurrentCeiling == 1800000;
      assert input3APatchCount higher.mobile.boot.stage-1.kernel.package == 0;
      assert threeAmp.mobile.hardware.charging.oneplus8InputCurrentCeiling == 3000000;
      assert threeAmp.mobile.hardware.charging.oneplus8BootInputCurrent == 1800000;
      assert input3APatchCount threeAmp.mobile.boot.stage-1.kernel.package == 1;
      assert failed threeAmp == [ ];
      assert threeKernel.qcomSmbxInputCurrentCeiling == 3000000;
      assert input3APatchCount threeKernel == 1;
      assert repeatedThreeKernel.drvPath == threeKernel.drvPath;
      assert
        backToNormal.config.mobile.boot.stage-1.kernel.package.qcomSmbxInputCurrentCeiling == 1800000;
      assert input3APatchCount backToNormal.config.mobile.boot.stage-1.kernel.package == 0;
      assert lateThree.config.boot.kernelParams == earlyVoice.config.boot.kernelParams;
      pkgs.writeText "oneplus8-charging-input-profile.json" (
        builtins.toJSON {
          defaultInputCeiling = higher.mobile.oneplus8.charging.maximumInputCurrent;
          explicitInputCeiling = threeAmp.mobile.oneplus8.charging.maximumInputCurrent;
          bootIntentUnchanged = true;
          voiceTransformIdempotent = true;
          defaultProfileRestored = true;
        }
      );

  charging-boot-contract =
    if !bootSupported then
      assert failed (configure { mobile.oneplus8.charging.applyDuringBoot = true; }).config != [ ];
      assert
        !(base.config.mobile.boot.stage-1.kernel.package.features.qcomSmbxHigherCurrent or false)
        || failed stage2Only == [ ];
      pkgs.writeText "oneplus8-charging-boot-contract.json" "Early charging is explicitly refused on older Mobile NixOS sources."
    else
      assert higher.mobile.oneplus8.charging.applyDuringBoot;
      assert higher.mobile.hardware.charging.oneplus8BootInputCurrent == 1800000;
      assert higher.mobile.boot.stage-1.battery.externalPower.enable;
      assert higher.mobile.boot.stage-1.battery.externalPower.charger == "pm8150b-charger";
      assert standard.mobile.hardware.charging.oneplus8BootInputCurrent == 900000;
      assert !standard.mobile.boot.stage-1.battery.externalPower.enable;
      assert stage2Only.mobile.hardware.charging.oneplus8BootInputCurrent == 900000;
      assert !stage2Only.mobile.boot.stage-1.battery.externalPower.enable;
      assert !base.config.mobile.boot.stage-1.battery.externalPower.enable;
      assert bootPatchCount earlyVoice == 1;
      assert bootPatchCount lateVoice == 1;
      assert bootPatchCount lateStandard == 0;
      assert bootPatchCount lateDisabled == 0;
      assert patchCount lateDisabled == 0;
      assert repeatedKernel.drvPath == higherKernel.drvPath;
      assert lateStandard.config.mobile.boot.stage-1.kernel.package.qcomSmbxBootInputCurrent == 900000;
      assert lateStandard.config.mobile.boot.stage-1.kernel.package.features.qcomSmbxHigherCurrentDtb;
      assert lateVoice.config.boot.kernelParams == stage2Only.boot.kernelParams;
      assert
        builtins.removeAttrs higherKernel.features [ "qcomSmbxHigherCurrentDtb" ]
        == builtins.removeAttrs lateStandard.config.mobile.boot.stage-1.kernel.package.features [
          "qcomSmbxHigherCurrentDtb"
        ];
      pkgs.writeText "oneplus8-charging-boot-contract.json" (
        builtins.toJSON {
          earlyHigher = true;
          lateHigher = true;
          lateStandard = true;
          ordinaryAndStage2OnlyRemain900mA = true;
        }
      );
  charging-boolean-parameters =
    let
      names = map (n: "qcom_smbx.${n}") [
        "watchdog_afp"
        "hold_balance"
        "sleep_monitor"
      ];
      selected = builtins.filter (
        p: builtins.any (n: p == n || pkgs.lib.hasPrefix (n + "=") p) names
      ) higher.boot.kernelParams;
    in
    assert pkgs.lib.assertMsg (
      selected == names
    ) "Charger boolean guards must use compact true flags for the OEM command-line budget";
    assert builtins.all (n: !(builtins.elem n base.config.boot.kernelParams)) names;
    pkgs.writeText "oneplus8-charging-boolean-parameters.json" (
      builtins.toJSON {
        compactGuards = selected;
        bytesSaved = 6;
      }
    );
  charging-voice-constructor-contract =
    if !(base.config.mobile.boot.stage-1.kernel.package.features.qcomSmbxHigherCurrent or false) then
      pkgs.writeText "oneplus8-charging-voice-constructor.json" "unsupported source; opt-in remains rejected"
    else
      assert pkgs.lib.assertMsg
        lateVoice.config.mobile.boot.stage-1.kernel.package.features.qcomSmbxHigherCurrentDtb
        "Late charging opt-in must survive the captured voice kernel";
      assert patchCount lateVoice == 1;
      assert patchCount earlyVoice == 1;
      assert failed lateVoice.config == [ ];
      pkgs.writeText "oneplus8-charging-voice-constructor.json" (
        builtins.toJSON {
          lateOptInSurvivesVoice = true;
          pairedPatchAppliedExactlyOnce = true;
        }
      );
  usb-drain-tests = pkgs.callPackage ../pkgs/oneplus8-usb-drain { };
  charging-policy-contract =
    assert !(base.config.systemd.user.services ? oneplus8-usb-drain);
    if !(base.config.mobile.boot.stage-1.kernel.package.features.qcomSmbxHigherCurrent or false) then
      assert !base.config.mobile.oneplus8.charging.enable;
      assert !(base.config.systemd.services ? oneplus8-charging-policy);
      assert failed higher != [ ];
      assert !(higher.systemd.services ? oneplus8-charging-policy);
      pkgs.writeText "oneplus8-charging-policy-contract.json" (
        builtins.toJSON {
          sourceSupportsHigherCurrent = false;
          enabledPolicyRefused = true;
          genericDisabled = true;
        }
      )
    else
      assert !base.config.mobile.oneplus8.charging.enable;
      assert !(base.config.systemd.services ? oneplus8-charging-policy);
      assert higher.systemd.user.services.oneplus8-usb-drain.wantedBy == [ "graphical-session.target" ];
      assert higher.systemd.user.services.oneplus8-usb-drain.partOf == [ "graphical-session.target" ];
      assert higher.systemd.user.services.oneplus8-usb-drain.serviceConfig.NoNewPrivileges;
      assert higher.mobile.oneplus8.charging.mode == "higher";
      assert higher.mobile.hardware.charging.oneplus8HigherCurrent;
      assert failed higher == [ ];
      assert builtins.length (failed unprotected) >= 3;
      assert text higher == text unrelated;
      assert text higher == text renamedHost;
      assert text higher != text standard;
      assert text higher != text changedKernel;
      assert
        higher.systemd.services.${service}.bindsTo
        == [ "sys-class-power_supply-pm8150b\\x2dcharger.device" ];
      assert higher.systemd.services.${service}.wantedBy == [ ];
      assert higher.systemd.services.${service}.serviceConfig.Type == "oneshot";
      assert higher.systemd.services.${service}.serviceConfig.RemainAfterExit;
      assert higher.systemd.services.${service}.serviceConfig.Restart == "no";
      assert !(higher.systemd.timers ? oneplus8-charging-policy);
      assert builtins.elem "CapabilityBoundingSet=" (pkgs.lib.splitString "\n" (text higher));
      pkgs.writeText "oneplus8-charging-policy-contract.json" (
        builtins.toJSON {
          sourceSupportsHigherCurrent = true;
          genericDisabled = true;
          unrelatedUnitUnchanged = true;
          modeAndKernelChangesUpdateUnit = true;
          serviceText = builtins.unsafeDiscardStringContext (text higher);
          udevRules = builtins.unsafeDiscardStringContext higher.services.udev.extraRules;
        }
      );
  charging-policy-tests = pkgs.callPackage ../pkgs/oneplus8-charging-policy {
    moduleNote = pkgs.writeText "offline-note-fixture" "offline-only";
  };
  charging-policy-udev-events =
    pkgs.runCommand "oneplus8-charging-udev-events"
      {
        nativeBuildInputs = [
          (pkgs.python3.withPackages (ps: [ ps.pygobject3 ]))
          pkgs.umockdev
        ];
        ruleSet = pkgs.writeText "oneplus8-charging.rules" higher.services.udev.extraRules;
      }
      ''
        export GI_TYPELIB_PATH=${pkgs.lib.getLib pkgs.umockdev}/lib/girepository-1.0:${pkgs.glib.out}/lib/girepository-1.0
        export SYSTEMD_DEVICE_VERIFY_SYSFS=0
        mkdir rules
        cp "$ruleSet" rules/99-charging.rules
        export RULES_DIR="$PWD/rules"
        export UDEVADM=${pkgs.systemd}/bin/udevadm
        umockdev-wrapper python3 -B -W error::ResourceWarning ${../pkgs/oneplus8-charging-policy/test_udev_events.py} -q > "$out" 2>&1 || {
          cat "$out"
          exit 1
        }
      '';
}
