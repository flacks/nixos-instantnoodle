{
  kernel,
  qcomteeProbe,
  lib,
  production ? false,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
let
  moduleName = if production then "oneplus8_sensor_smem" else "oneplus8_sensor_smem_probe";
  firmwareName =
    if production then "oneplus8-stock-sensors/slpi.mdt" else "oneplus8-stock-sensor-probe/slpi.mdt";
in
kernel.overrideAttrs (old: {
  pname = if production then "oneplus8-sensor-smem" else "oneplus8-sensor-smem-probe";
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp "$buildRoot/.config" ${qcomteeProbe}/share/qcomtee-probe/baseline.config
    test "$(cat ${qcomteeProbe}/share/qcomtee-probe/baseline-kernel)" = '${kernel}'
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
  '';
  buildFlags = [ "modules_prepare" ];
  postBuild = (old.postBuild or "") + ''
    cp ${qcomteeProbe}/share/qcomtee-probe/Module.symvers "$buildRoot/Module.symvers"
    mkdir "$buildRoot/sensor-probe"
    cp ${./probe.c} "$buildRoot/sensor-probe/probe.c"
    cp ${./stock-config.h} "$buildRoot/sensor-probe/stock-config.h"
    printf '%s\n' 'obj-m += ${moduleName}.o' \
      '${moduleName}-y := probe.o' > "$buildRoot/sensor-probe/Makefile"
    printf '#define STOCK_FIRMWARE "%s"\n' '${firmwareName}' > "$buildRoot/sensor-probe/firmware-path.h"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/sensor-probe" modules
    nm -u "$buildRoot/sensor-probe/${moduleName}.ko" | awk '{print $2}' > "$buildRoot/undefined-symbols"
    while read -r symbol; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" ${kernel}/System.map
    done < "$buildRoot/undefined-symbols"
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/sensor-probe"
    cp "$buildRoot/sensor-probe/${moduleName}.ko" "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/sensor-probe/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/sensor-probe/"
    printf '%s\n' '${kernel}' > "$out/share/sensor-probe/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description =
      if production then
        "Stock sensor SMEM configuration for OnePlus 8"
      else
        "Opt-in stock sensor configuration diagnostic for OnePlus 8";
  };
})
