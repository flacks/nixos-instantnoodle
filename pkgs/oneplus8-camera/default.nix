{
  kernel,
  qcomteeProbe,
  lib,
  fetchurl,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
let
  sensorSource = fetchurl {
    url = "https://raw.githubusercontent.com/torvalds/linux/b272a1780e8515617fed2564edccb8da8431d707/drivers/media/i2c/imx471.c";
    hash = "sha256-Qbvr0ajx5swGKcCdAdJJJ+YvZMDRBeEK6fLlWXeroqw=";
  };
in
kernel.overrideAttrs (old: {
  pname = "oneplus8-camera-imx471";
  postPatch = (old.postPatch or "") + lib.optionalString (kernel.version != "7.3.7") ''
    test ! -e drivers/media/i2c/imx471.c
    cp ${sensorSource} drivers/media/i2c/imx471.c
  '' + ''
    patch -p1 --fuzz=0 < ${./imx471-of-supplies.patch}
    patch -p1 --fuzz=0 < ${./imx471-test-pattern-width.patch}
    patch -p1 --fuzz=0 < ${./imx471-crop.patch}
    patch -p1 --fuzz=0 < ${./imx471-binned-mode.patch}
    patch -p1 --fuzz=0 < ${./imx471-preview-timing.patch}
    patch -p1 --fuzz=0 --no-backup-if-mismatch < ${./imx471-analogue-gain-range.patch}
  '';
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp "$buildRoot/.config" ${qcomteeProbe}/share/qcomtee-probe/baseline.config
    test "$(cat ${qcomteeProbe}/share/qcomtee-probe/baseline-kernel)" = '${kernel}'
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx 'CONFIG_V4L2_CCI=m' "$buildRoot/.config"
    grep -qx 'CONFIG_V4L2_CCI_I2C=m' "$buildRoot/.config"
  '';
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${qcomteeProbe}/share/qcomtee-probe/Module.symvers "$buildRoot/Module.symvers"
    mkdir "$buildRoot/camera"
    cp "$NIX_BUILD_TOP/$sourceRoot/drivers/media/i2c/imx471.c" "$buildRoot/camera/"
    # Rebuild only the exact baseline CCI helper to obtain its real modpost
    # exports. It is not installed or substituted for the phone's helper.
    cp "$NIX_BUILD_TOP/$sourceRoot/drivers/media/v4l2-core/v4l2-cci.c" "$buildRoot/camera/"
    printf '%s\n' 'obj-m += v4l2-cci.o imx471.o' > "$buildRoot/camera/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/camera" modules
    nm ${kernel}/lib/modules/${kernel.modDirVersion}/kernel/drivers/media/v4l2-core/v4l2-cci.ko \
      | awk '/ __ksymtab_/ { print $3 }' | sort > "$buildRoot/baseline-cci-exports"
    nm "$buildRoot/camera/v4l2-cci.ko" \
      | awk '/ __ksymtab_/ { print $3 }' | sort > "$buildRoot/rebuilt-cci-exports"
    test -s "$buildRoot/baseline-cci-exports"
    cmp "$buildRoot/baseline-cci-exports" "$buildRoot/rebuilt-cci-exports"
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-camera"
    cp "$buildRoot/camera/imx471.ko" "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-camera/baseline.config"
    cp "$buildRoot/camera/Module.symvers" "$buildRoot/baseline-cci-exports" \
      "$out/share/oneplus8-camera/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-camera/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Exact-kernel IMX471 camera module for OnePlus 8 development";
    license = lib.licenses.gpl2Only;
  };
})
