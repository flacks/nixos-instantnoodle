{ pkgs, base }:
let
  plain = base.config.mobile.boot.stage-1.kernel.package;
  enabled =
    (base.eval.extendModules {
      modules = [ { mobile.hardware.charging.oneplus8HigherCurrent = true; } ];
    }).config;
  kernel = enabled.mobile.boot.stage-1.kernel.package;
  optInName = "0107-arm64-dts-qcom-instantnoodle-higher-current-opt-in.patch";
  taperSupported = plain.features.qcomSmbxVoltageTaper or false;
  taperName = "0115-arm64-dts-qcom-instantnoodle-voltage-taper.patch";
  names = k: map (p: baseNameOf (toString p)) k.patches;
in
{
  charging-hardware-contract =
    if !(plain.features.qcomSmbxHigherCurrent or false) then
      assert !(plain.features.qcomSmbxHigherCurrentDtb or false);
      pkgs.writeText "oneplus8-charging-hardware-contract.json" (
        builtins.toJSON {
          sourceSupportsHigherCurrent = false;
          defaultEnabled = false;
        }
      )
    else
      assert !(base.config.mobile.hardware.charging.oneplus8HigherCurrent);
      assert !(plain.features.qcomSmbxHigherCurrentDtb or false);
      assert !(builtins.elem optInName (names plain));
      assert kernel.features.qcomSmbxHigherCurrent;
      assert kernel.features.qcomSmbxHigherCurrentDtb;
      assert builtins.length (builtins.filter (name: name == optInName) (names kernel)) == 1;
      assert
        builtins.length kernel.patches == builtins.length plain.patches + (if taperSupported then 2 else 1);
      assert !(builtins.elem taperName (names plain));
      assert (kernel.features.qcomSmbxVoltageTaperDtb or false) == taperSupported;
      assert (builtins.elem taperName (names kernel)) == taperSupported;
      assert enabled.boot.kernelParams == base.config.boot.kernelParams;
      pkgs.writeText "oneplus8-charging-hardware-contract.json" (
        builtins.toJSON {
          sourceSupportsHigherCurrent = true;
          defaultEnabled = false;
          optInPatch = optInName;
          enabledKernel = builtins.unsafeDiscardStringContext kernel.drvPath;
          disabledKernel = builtins.unsafeDiscardStringContext plain.drvPath;
        }
      );
}
