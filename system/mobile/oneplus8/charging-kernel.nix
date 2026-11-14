{
  kernel,
  lib,
  higherCurrent ? true,
  bootInputCurrent ? 900000,
}:

# A voice constructor can capture an earlier kernel. Transform only the owned
# charging DTS deltas on that final package, preserving its other wrappers.
assert kernel.system == "aarch64-linux";
assert builtins.elem bootInputCurrent [
  900000
  1800000
];
assert bootInputCurrent == 900000 || higherCurrent;
let
  bootSupported = kernel.features.qcomSmbxBootInputRequest or false;
  pairedPatch = kernel.qcomSmbxHigherCurrentDtbPatch or null;
  bootPatch = kernel.qcomSmbxBootInputDtbPatch or null;
  oldPaired = kernel.features.qcomSmbxHigherCurrentDtb or false;
  oldBoot = kernel.qcomSmbxBootInputCurrent or 900000;
  changed = oldPaired != higherCurrent || oldBoot != bootInputCurrent;
  owned = builtins.filter (p: p != null) [
    pairedPatch
    bootPatch
  ];
  patches = lib.unique (
    builtins.filter (p: !(builtins.elem p owned)) kernel.patches
    ++ lib.optional higherCurrent pairedPatch
    ++ lib.optional (bootInputCurrent == 1800000) bootPatch
  );
in
assert lib.assertMsg (
  !higherCurrent || (kernel.features.qcomSmbxHigherCurrent or false)
) "Higher-current charging requires the matching charger driver.";
assert lib.assertMsg (
  !changed || pairedPatch != null
) "Extended charging kernels require the matching Mobile NixOS DTS patch metadata.";
assert lib.assertMsg (
  bootInputCurrent == 900000 || (bootSupported && bootPatch != null)
) "Higher boot input requires the matching driver and startup DTS patch metadata.";
if !changed then
  kernel
else
  kernel.overrideAttrs (old: {
    inherit patches;
    passthru =
      (old.passthru or { })
      // {
        features = (old.passthru.features or { }) // {
          qcomSmbxHigherCurrentDtb = higherCurrent;
        };
      }
      // lib.optionalAttrs bootSupported {
        qcomSmbxBootInputCurrent = bootInputCurrent;
      };
  })
