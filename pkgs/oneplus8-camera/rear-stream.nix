{
  kernel,
  qcomteeProbe,
  lib,
  python3,
}:

let
  release = import ../../system/mobile/linux-7.3 { version = kernel.version; inherit lib; };
in
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-camera-rear-stream";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
  postPatch = (old.postPatch or "") + ''
    patch -p1 --fuzz=0 < ${release.patch ./camss-cphy-upstream.patch}
    patch -p1 --fuzz=0 < ${./camss-sm8250-cphy.patch}
    patch -p1 --fuzz=0 < ${./camss-stream-diagnostics.patch}
    patch -p1 --fuzz=0 < ${./camss-camnoc-clock.patch}
    python3 -B ${./test_receiver.py} drivers/media/platform/qcom/camss
  '';
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp "$buildRoot/.config" ${qcomteeProbe}/share/qcomtee-probe/baseline.config
    test "$(cat ${qcomteeProbe}/share/qcomtee-probe/baseline-kernel)" = '${kernel}'
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx 'CONFIG_VIDEO_QCOM_CAMSS=m' "$buildRoot/.config"
  '';
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${qcomteeProbe}/share/qcomtee-probe/Module.symvers "$buildRoot/Module.symvers"
    cp -r "$NIX_BUILD_TOP/$sourceRoot/drivers/media/platform/qcom/camss" "$buildRoot/camss"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/camss" modules
    mkdir "$buildRoot/rear-sensor"
    cp ${./imx586.c} "$buildRoot/rear-sensor/imx586.c"
    printf '%s\n' 'obj-m += imx586.o' > "$buildRoot/rear-sensor/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/rear-sensor" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-camera"
    cp "$buildRoot/camss/qcom-camss.ko" "$buildRoot/rear-sensor/imx586.ko" \
      "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-camera/baseline.config"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-camera/baseline-kernel"
    # aggregateModules passes this directory explicitly to depmod. Prefer
    # the exact-kernel receiver over the original D-PHY-only module.
    mkdir -p "$out/etc/depmod.d"
    printf '%s\n' 'override qcom-camss * extra' > "$out/etc/depmod.d/oneplus8-camss.conf"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Exact-kernel SM8250 C-PHY and OnePlus 8 IMX586 development modules";
    license = lib.licenses.gpl2Only;
  };
})
