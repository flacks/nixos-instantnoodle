{ pkgs, bundle }:
let
  inherit (pkgs) lib;
  # A flake input is fetched wholesale before this function can filter it.
  # Accept an external directory directly, never an input attrset or an
  # interpolated (already imported) string carrying store context.
  bundlePath =
    if
      !(builtins.isPath bundle || builtins.isString bundle)
      || (builtins.isString bundle && builtins.hasContext bundle)
      || !(lib.hasPrefix "/" (toString bundle))
    then
      throw "mkFirmwarePackages: bundle must be a direct absolute directory path/string, not a flake input"
    else
      /. + toString bundle;
  catalogue = builtins.fromJSON (builtins.readFile ./catalogue.json);
  # Select individual allowlisted paths before importing anything into the store.
  # An adjacent EFS, calibration or credential file never enters this source.
  source = lib.fileset.toSource {
    root = bundlePath;
    fileset = lib.fileset.unions (
      [ (bundlePath + "/manifest.json") ]
      ++ lib.concatMap (
        group:
        map (name: bundlePath + "/${group}/${name}") (builtins.attrNames catalogue.groups.${group}.files)
      ) (builtins.attrNames catalogue.groups)
    );
  };
  verify = ''
    ${pkgs.python3}/bin/python3 ${./.}/bundle.py verify ${source}
  '';
  sensorManifest = pkgs.writeText "oneplus8-sensor-firmware.json" (
    builtins.toJSON catalogue.groups.sensors
  );
  mk =
    name: script:
    pkgs.runCommand name {
      meta = {
        license = lib.licenses.unfree;
        sourceProvenance = [ lib.sourceTypes.binaryFirmware ];
      };
      passthru.firmwareSource = source;
    } (verify + script);
in
{
  modem = mk "oneplus8-owner-modem-firmware" ''
    mkdir -p "$out/lib/firmware/qcom/sdx55m"
    cp ${source}/modem/* "$out/lib/firmware/qcom/sdx55m/"
    printf '%s\n' ${lib.escapeShellArg catalogue.modem_set_id} > "$out/lib/firmware/.oneplus8-sdx55-set-id"
  '';
  runtime = mk "oneplus8-owner-runtime-firmware" ''
    mkdir -p "$out"
    cp ${source}/runtime/* "$out/"
  '';
  sensors = mk "oneplus8-owner-sensor-firmware" ''
    mkdir -p "$out/lib/firmware/oneplus8-stock-sensors" "$out/share/oneplus8-sensors"
    cp ${source}/sensors/* "$out/lib/firmware/oneplus8-stock-sensors/"
    cp ${sensorManifest} "$out/share/oneplus8-sensors/firmware.json"
  '';
}
