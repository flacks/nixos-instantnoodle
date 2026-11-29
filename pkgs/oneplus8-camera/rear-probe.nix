{
  kernel,
  qcomteeProbe,
  lib,
  ultrawide ? false,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
let
  module = if ultrawide then "oneplus8-imx481-probe" else "oneplus8-imx586-probe";
  source = if ultrawide then ./ultrawide-probe.c else ./rear-probe.c;
in
kernel.overrideAttrs (old: {
  pname = if ultrawide then "oneplus8-camera-ultrawide-probe" else "oneplus8-camera-rear-probe";
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp "$buildRoot/.config" ${qcomteeProbe}/share/qcomtee-probe/baseline.config
    test "$(cat ${qcomteeProbe}/share/qcomtee-probe/baseline-kernel)" = '${kernel}'
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
  '';
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${qcomteeProbe}/share/qcomtee-probe/Module.symvers "$buildRoot/Module.symvers"
    mkdir "$buildRoot/rear-probe"
    cp ${source} "$buildRoot/rear-probe/${module}.c"
    printf '%s\n' 'obj-m += ${module}.o' > "$buildRoot/rear-probe/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/rear-probe" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-camera"
    cp "$buildRoot/rear-probe/${module}.ko" \
      "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-camera/baseline.config"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-camera/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Exact-kernel OnePlus 8 rear camera identification probe";
    license = lib.licenses.gpl2Only;
  };
})
