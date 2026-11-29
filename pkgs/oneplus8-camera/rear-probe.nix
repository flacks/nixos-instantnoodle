{
  kernel,
  qcomteeProbe,
  lib,
  ultrawide ? false,
  sensor ? (if ultrawide then "imx481" else "imx586"),
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
let
  probes = {
    imx586 = {
      source = ./rear-probe.c;
      name = "rear";
    };
    imx481 = {
      source = ./ultrawide-probe.c;
      name = "ultrawide";
    };
    gc2375 = {
      source = ./macro-probe.c;
      name = "macro";
    };
  };
  inherit (probes.${sensor}) name source;
  module = "oneplus8-${sensor}-probe";
in
kernel.overrideAttrs (old: {
  pname = "oneplus8-camera-${name}-probe";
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
