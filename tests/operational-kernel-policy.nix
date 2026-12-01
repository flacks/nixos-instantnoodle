{ pkgs, inputs }:
let
  gate = import "${inputs.mobile-nixos-oneplus8}/devices/families/sm8250-mainline/kernel/recovery/baseline.nix";
  features = [
    "embeddedMhiAsyncRecovery"
    "embeddedMhiResumePolling"
    "qcomPcieControllerRebind"
    "sdx55ResetSequence"
    "sdx55D3hotShutdown"
    "mhiResumeRegisterValidity"
    "qrtrMhiResumeLifecycle"
  ];
  kernel = {
    drvPath = "/nix/store/00000000000000000000000000000000-phone-kernel.drv";
    system = "aarch64-linux";
    version = "7.1.9";
    src = "/nix/store/61n56xm0f99hn5rzpl9nhj77malkcmzq-source";
    features = pkgs.lib.genAttrs features (_: true);
  };
  admits =
    k:
    gate {
      kernel = k;
      inherit (pkgs) lib;
    };
  diagnostic =
    k: expectedKernelDrv:
    gate {
      kernel = k;
      inherit expectedKernelDrv;
      inherit (pkgs) lib;
    };
  checks = {
    configuredKernel = admits kernel;
    anotherAppConfiguration = admits (kernel // { drvPath = "another-native-configuration"; });
    rejectsOtherSource = !admits (kernel // { src = "unqualified-source"; });
    rejectsOtherVersion = !admits (kernel // { version = "7.2.0"; });
    rejectsOtherArchitecture = !admits (kernel // { system = "x86_64-linux"; });
    rejectsMissingFeatures = builtins.all (
      feature: !admits (kernel // { features = builtins.removeAttrs kernel.features [ feature ]; })
    ) features;
    rejectsDisabledFeatures = builtins.all (
      feature:
      !admits (
        kernel
        // {
          features = kernel.features // {
            ${feature} = false;
          };
        }
      )
    ) features;
    diagnosticIdentityPreserved = diagnostic kernel kernel.drvPath;
    diagnosticMismatchRejected = !diagnostic kernel "a-different-qualified-diagnostic";
    diagnosticCannotFallbackToSource = !diagnostic kernel "";
    diagnosticStillUsesExactIdentity = diagnostic (
      kernel // { src = "diagnostic-source-already-bound-by-its-build"; }
    ) kernel.drvPath;
  }
  //
    pkgs.lib.optionalAttrs
      (builtins.pathExists "${inputs.mobile-nixos-oneplus8}/devices/families/sm8250-mainline/kernel/linux-7.3/default.nix")
      {
        stableKernel = admits (
          kernel
          // {
            version = "7.3.7";
            src = "/nix/store/0vhcr475jcpl06s05nbxwbim3j9aajyi-source";
          }
        );
        rejectsMixedSource = !admits (kernel // { version = "7.3.7"; });
      };
in
{
  operational-kernel-policy =
    assert pkgs.lib.all (x: x) (builtins.attrValues checks);
    pkgs.writeText "operational-kernel-policy.json" (builtins.toJSON checks);
}
