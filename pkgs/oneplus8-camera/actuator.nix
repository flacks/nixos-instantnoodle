{
  kernel,
  qcomteeProbe,
  lib,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-camera-actuator";
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp "$buildRoot/.config" ${qcomteeProbe}/share/qcomtee-probe/baseline.config
    test "$(cat ${qcomteeProbe}/share/qcomtee-probe/baseline-kernel)" = '${kernel}'
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx 'CONFIG_V4L2_CCI_I2C=m' "$buildRoot/.config"
  '';
  buildFlags = [ "modules_prepare" ];
  postBuild = (old.postBuild or "") + ''
    cp ${qcomteeProbe}/share/qcomtee-probe/Module.symvers "$buildRoot/Module.symvers"
    mkdir "$buildRoot/actuator"
    cp ${./lc898217xc.c} "$buildRoot/actuator/lc898217xc.c"
    # The baseline exports include built-in media core, but not modular CCI.
    # Rebuild its unchanged source for modpost; retain the installed helper.
    cp "$NIX_BUILD_TOP/$sourceRoot/drivers/media/v4l2-core/v4l2-cci.c" \
      "$buildRoot/actuator/v4l2-cci.c"
    printf '%s\n' 'obj-m += lc898217xc.o v4l2-cci.o' > "$buildRoot/actuator/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/actuator" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-camera"
    cp "$buildRoot/actuator/lc898217xc.ko" "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-camera/baseline.config"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-camera/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Exact-kernel LC898217XC lens actuator development module";
    license = lib.licenses.gpl2Plus;
  };
})
