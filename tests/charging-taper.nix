{
  pkgs,
  base,
  inputs,
}:
let
  plain = base.config.mobile.boot.stage-1.kernel.package;
  taperPath =
    inputs.mobile-nixos-oneplus8
    + "/devices/families/sm8250-mainline/kernel/patches/0115-arm64-dts-qcom-instantnoodle-voltage-taper.patch";
  sourceHasTaper = builtins.pathExists taperPath;
  transform =
    kernel: higher:
    import ../system/mobile/oneplus8/charging-kernel.nix {
      inherit kernel;
      lib = pkgs.lib;
      higherCurrent = higher;
      higherInputCurrent = if higher then 3000000 else 1800000;
      bootInputCurrent = if higher then 1800000 else 900000;
    };
  # Metadata-only constructor fixture. It is evaluated, never built/applied.
  marker = if sourceHasTaper then taperPath else ./fixtures/voltage-taper-marker.patch;
  captured = plain.overrideAttrs (old: {
    passthru = (old.passthru or { }) // {
      qcomSmbxTaperDtbPatch = marker;
      features = (old.passthru.features or { }) // {
        qcomSmbxVoltageTaper = true;
        qcomSmbxVoltageTaperDtb = false;
      };
    };
  });
  high = transform captured true;
  low = transform high false;
  missingPatch = high.overrideAttrs (old: {
    patches = builtins.filter (p: toString p != toString marker) old.patches;
  });
  duplicatePatch = high.overrideAttrs (old: {
    patches = old.patches ++ [ marker ];
  });
  missingMetadata = captured.overrideAttrs (old: {
    passthru = (old.passthru or { }) // {
      qcomSmbxTaperDtbPatch = null;
    };
  });
  count = kernel: builtins.length (builtins.filter (p: toString p == toString marker) kernel.patches);
in
{
  charging-taper-contract =
    if !(plain.features.qcomSmbxHigherCurrent or false) then
      pkgs.writeText "oneplus8-charging-taper-contract.json" "Legacy source without higher-current support."
    else
      assert !sourceHasTaper || (plain.features.qcomSmbxVoltageTaper or false);
      assert !sourceHasTaper || toString plain.qcomSmbxTaperDtbPatch == toString taperPath;
      assert count captured == 0;
      assert count high == 1;
      assert high.features.qcomSmbxVoltageTaperDtb;
      assert (transform high true).drvPath == high.drvPath;
      assert count (transform missingPatch true) == 1;
      assert count (transform duplicatePatch true) == 1;
      assert !(builtins.tryEval (transform missingMetadata true).drvPath).success;
      assert count low == 0;
      assert !low.features.qcomSmbxVoltageTaperDtb;
      assert (transform low false).drvPath == low.drvPath;
      pkgs.writeText "oneplus8-charging-taper-contract.json" (
        builtins.toJSON {
          sourceSupportsTaper = sourceHasTaper;
          lateConstructorSelectsExactlyOnce = true;
          disabledRemovesTaper = true;
          repeatedTransformIsIdempotent = true;
        }
      );
}
