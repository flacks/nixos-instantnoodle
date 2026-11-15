{
  kernel,
  lib,
  higherCurrent ? true,
  higherInputCurrent ? 1800000,
  bootInputCurrent ? 900000,
}:

# A voice constructor can capture an earlier kernel. Transform only the owned
# charging DTS deltas on that final package, preserving its other wrappers.
assert kernel.system == "aarch64-linux";
assert builtins.elem higherInputCurrent [
  1800000
  3000000
];
assert higherInputCurrent == 1800000 || higherCurrent;
assert builtins.elem bootInputCurrent [
  900000
  1800000
];
assert bootInputCurrent == 900000 || higherCurrent;
let
  bootSupported = kernel.features.qcomSmbxBootInputRequest or false;
  pairedPatch = kernel.qcomSmbxHigherCurrentDtbPatch or null;
  bootPatch = kernel.qcomSmbxBootInputDtbPatch or null;
  input3APatch = kernel.qcomSmbxInput3ADtbPatch or null;
  taperSupported = kernel.features.qcomSmbxVoltageTaper or false;
  taperPatch = kernel.qcomSmbxTaperDtbPatch or null;
  selectTaper = higherCurrent && taperSupported;
  oldTaper = kernel.features.qcomSmbxVoltageTaperDtb or false;
  taperCount = builtins.length (builtins.filter (p: p == taperPatch) kernel.patches);
  oldPaired = kernel.features.qcomSmbxHigherCurrentDtb or false;
  oldBoot = kernel.qcomSmbxBootInputCurrent or 900000;
  oldCeiling = kernel.qcomSmbxInputCurrentCeiling or 1800000;
  changed =
    oldPaired != higherCurrent
    || oldBoot != bootInputCurrent
    || oldCeiling != higherInputCurrent
    || oldTaper != selectTaper
    || taperCount != (if selectTaper then 1 else 0);
  owned = builtins.filter (p: p != null) [
    pairedPatch
    bootPatch
    input3APatch
    taperPatch
  ];
  patches = lib.unique (
    builtins.filter (p: !(builtins.elem p owned)) kernel.patches
    ++ lib.optional higherCurrent pairedPatch
    ++ lib.optional selectTaper taperPatch
    ++ lib.optional (bootInputCurrent == 1800000) bootPatch
    ++ lib.optional (higherCurrent && higherInputCurrent == 3000000) input3APatch
  );
in
assert lib.assertMsg (
  !selectTaper || taperPatch != null
) "Voltage taper requires the matching Mobile NixOS owned DTS patch metadata.";
assert lib.assertMsg (
  higherInputCurrent == 1800000
  || ((kernel.features.qcomSmbxInput3A or false) && input3APatch != null)
) "The 3 A input profile requires the matching charger driver and owned DTS patch.";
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
        qcomSmbxInputCurrentCeiling = higherInputCurrent;
        features = (old.passthru.features or { }) // {
          qcomSmbxHigherCurrentDtb = higherCurrent;
          qcomSmbxVoltageTaperDtb = selectTaper;
        };
      }
      // lib.optionalAttrs bootSupported {
        qcomSmbxBootInputCurrent = bootInputCurrent;
      };
  })
