{ kernel, lib }:

# A constructor can retain the kernel from before a later configuration
# extension. Transform that final package without dropping its voice/recovery
# wrappers or rebuilding it through the original factory's override function.
assert kernel.system == "aarch64-linux";
if kernel.features.qcomSmbxHigherCurrentDtb or false then
  kernel
else
  assert lib.assertMsg (kernel.features.qcomSmbxHigherCurrent or false
  ) "Higher-current charging requires the matching charger driver.";
  assert lib.assertMsg (
    kernel ? qcomSmbxHigherCurrentDtbPatch
  ) "Extended charging kernels require the matching Mobile NixOS DTS patch metadata.";
  kernel.overrideAttrs (old: {
    patches = lib.unique ((old.patches or [ ]) ++ [ kernel.qcomSmbxHigherCurrentDtbPatch ]);
    passthru = (old.passthru or { }) // {
      features = (old.passthru.features or { }) // {
        qcomSmbxHigherCurrentDtb = true;
      };
    };
  })
