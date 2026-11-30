{
  lib,
  runCommand,
  python3,
  rearTuning,
  ultrawide ? false,
  lensShadingCalibration ? null,
}:

let
  installUltrawide = lib.optionalString ultrawide ''
    cp ${./imx481.yaml} "$out/simple/imx481.yaml"
  '';
  generator = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./factory.py
      ./shading.py
      ./software_profile.py
    ];
  };
in
if lensShadingCalibration == null then
  runCommand "oneplus8-camera-tuning" { } (
    ''
      mkdir -p "$out/simple"
      cp ${./imx471.yaml} "$out/simple/imx471.yaml"
      cp ${rearTuning} "$out/simple/imx586.yaml"
    ''
    + installUltrawide
  )
else
  runCommand "oneplus8-camera-tuning"
    {
      nativeBuildInputs = [ (python3.withPackages (p: [ p.pyyaml ])) ];
    }
    (
      ''
        mkdir -p "$out/simple"
        cp ${./imx471.yaml} "$out/simple/imx471.yaml"
        python3 -B ${generator}/software_profile.py \
          ${./imx586-lsc40-development.json} ${lensShadingCalibration} \
          --base ${rearTuning} > "$out/simple/imx586.yaml"
      ''
      + installUltrawide
    )
