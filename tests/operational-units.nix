{
  pkgs,
  base,
  self,
}:
let
  operational = base.eval.extendModules {
    modules = [
      {
        hardware.embeddedSdx55 = {
          operationalRecovery.enable = true;
          bootTransfer.enable = true;
        };
        mobile.oneplus8 = {
          gnss.enable = true;
          ims.enable = true;
          voiceRuntime = {
            enable = true;
            prepareAtBoot = true;
          };
          voicePCM = {
            enable = true;
            routeExecutor.enable = true;
          };
        };
      }
    ];
  };
  # The systemd loader runs on x86 without building/executing ARM commands.
  template = pkgs.writeText "operational-ModemManager.service" (
    builtins.unsafeDiscardStringContext operational.config.systemd.units."ModemManager@.service".text
  );
in
{
  operational-boot-policy =
    let
      option = "mhi_pci_generic.operational_pmic_reset";
      selected =
        config:
        builtins.filter (p: p == option || pkgs.lib.hasPrefix "${option}=" p) config.boot.kernelParams;
      enabled = operational.config;
      disabled = base.config;
      declared = self.lib.mkOnePlus8OperationalModem base.eval;
      optedOut = self.lib.mkOnePlus8OperationalModem (
        base.eval.extendModules {
          modules = [
            ({ lib, ... }: { hardware.embeddedSdx55.operationalRecovery.enable = lib.mkForce false; })
          ];
        }
      );
      conflicting = operational.extendModules {
        modules = [ { boot.kernelParams = [ "${option}=0" ]; } ];
      };
      duplicate = operational.extendModules { modules = [ { boot.kernelParams = [ option ]; } ]; };
      conflictingMode = operational.extendModules {
        modules = [ { boot.kernelParams = [ "mhi_pci_generic.operational_recovery=0" ]; } ];
      };
      duplicateMode = operational.extendModules {
        modules = [ { boot.kernelParams = [ "mhi_pci_generic.operational_recovery=1" ]; } ];
      };
      rejects =
        message: configuration:
        builtins.any (a: !a.assertion && a.message == message) configuration.config.assertions;
    in
    assert pkgs.lib.assertMsg (
      selected enabled == [ option ]
    ) "Enabling operational recovery must select exactly the tested bare PMIC backend option";
    assert selected disabled == [ ];
    assert declared.config.hardware.embeddedSdx55.operationalRecovery.enable;
    assert !optedOut.config.hardware.embeddedSdx55.operationalRecovery.enable;
    assert selected optedOut.config == [ ];
    assert pkgs.lib.assertMsg (
      optedOut.config.system.preSwitchChecks ? oneplus8OperationalKernelMode
    ) "Returning to legacy ownership must guard the immutable boot mode";
    assert rejects "Operational recovery requires exactly one bare PMIC reset boot option." conflicting;
    assert rejects "Operational recovery requires exactly one bare PMIC reset boot option." duplicate;
    assert pkgs.lib.assertMsg
      (rejects "Operational modem startup requires exactly one enabled kernel-mode parameter." conflictingMode)
      "Conflicting operational-mode values must be rejected";
    assert rejects "Operational modem startup requires exactly one enabled kernel-mode parameter."
      duplicateMode;
    assert rejects "Operational recovery requires the qualified retained PMIC reset kernel."
      operational;
    assert pkgs.lib.assertMsg (
      enabled.system.preSwitchChecks ? oneplus8OperationalKernelMode
    ) "A live operational migration must check immutable boot mode before activation";
    assert
      enabled.system.preSwitchChecks.oneplus8OperationalKernelMode
      == import ../system/mobile/oneplus8/operational-switch-check.nix { inherit (pkgs) lib; };
    assert
      optedOut.config.system.preSwitchChecks.oneplus8OperationalKernelMode
      == import ../system/mobile/oneplus8/operational-switch-check.nix {
        inherit (pkgs) lib;
        operational = false;
      };
    assert enabled.systemd.services.embedded-sdx55-operational.restartIfChanged == false;
    assert enabled.systemd.services.embedded-sdx55-operational.stopIfChanged == false;
    pkgs.writeText "operational-modem-boot-policy.json" (
      builtins.toJSON {
        enabled = selected enabled;
        disabled = selected disabled;
      }
    );
  operational-unit-loading =
    pkgs.runCommand "operational-modem-unit-loading"
      {
        nativeBuildInputs = [
          pkgs.python3
          pkgs.systemd
          pkgs.coreutils
        ];
      }
      ''
        python3 -B ${./operational-units.py} ${template}
        touch "$out"
      '';
}
