{
  kernel,
  qcomteeProbe,
  lib,
  validateControls ? false,
  h264Level52 ? false,
}:

# The level extension uses the fully patched camera kernel. The earlier
# diagnostic variants apply their IOVA and control patches to a base kernel.
let
  release = import ../../system/mobile/linux-7.3 { version = kernel.version; inherit lib; };
in
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname =
    if h264Level52 then
      "oneplus8-venus-h264-level52"
    else if validateControls then
      "oneplus8-venus-controls"
    else
      "oneplus8-venus-iova";
  postPatch =
    (old.postPatch or "")
    + lib.optionalString (!h264Level52 && kernel.version != "7.3.7") ''
      patch -p1 --fuzz=0 < ${./reserve-low-iova.patch}
    ''
    + lib.optionalString (validateControls && !h264Level52) ''
      patch -p1 --fuzz=0 < ${./reject-baseline-cabac.patch}
    ''
    + lib.optionalString h264Level52 ''
      patch -p1 --fuzz=0 < ${./h264-level-52.patch}
      patch -p1 --fuzz=0 < ${release.patch ./sm8250-encoder-work-route.patch}
    ''
    + lib.optionalString (h264Level52 && release.stable) ''
      python3 -B ${./test-level.py} drivers/media/platform/qcom/venus
      python3 -B ${./test-work-route.py} drivers/media/platform/qcom/venus
    '';
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp "$buildRoot/.config" ${qcomteeProbe}/share/qcomtee-probe/baseline.config
    test "$(cat ${qcomteeProbe}/share/qcomtee-probe/baseline-kernel)" = '${kernel}'
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx 'CONFIG_VIDEO_QCOM_VENUS=m' "$buildRoot/.config"
  '';
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${qcomteeProbe}/share/qcomtee-probe/Module.symvers "$buildRoot/Module.symvers"
    cp -r "$NIX_BUILD_TOP/$sourceRoot/drivers/media/platform/qcom/venus" "$buildRoot/venus"
    # Compile the unchanged modular dependencies for their actual exports.
    # Their binaries are checked against the baseline and are not installed.
    cp "$NIX_BUILD_TOP/$sourceRoot/drivers/media/v4l2-core/v4l2-mem2mem.c" "$buildRoot/venus/"
    cp "$NIX_BUILD_TOP/$sourceRoot/drivers/media/common/videobuf2/videobuf2-dma-contig.c" "$buildRoot/venus/"
    printf '%s\n' 'obj-m += v4l2-mem2mem.o videobuf2-dma-contig.o' >> "$buildRoot/venus/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/venus" modules
    for helper in v4l2-core/v4l2-mem2mem common/videobuf2/videobuf2-dma-contig; do
      name="''${helper##*/}"
      nm ${kernel}/lib/modules/${kernel.modDirVersion}/kernel/drivers/media/"$helper.ko" \
        | awk '/ __ksymtab_/ { print $3 }' | sort > "$buildRoot/$name-baseline-exports"
      nm "$buildRoot/venus/$name.ko" \
        | awk '/ __ksymtab_/ { print $3 }' | sort > "$buildRoot/$name-rebuilt-exports"
      test -s "$buildRoot/$name-baseline-exports"
      cmp "$buildRoot/$name-baseline-exports" "$buildRoot/$name-rebuilt-exports"
    done
    cmp "$buildRoot/.config" ${kernel}/build.config
  '' + lib.optionalString (h264Level52 && lib.versionAtLeast kernel.version "7.2") ''
    # Verify the SM8250 parent alias on the actual module udev will load.
    grep -Fxq '# CONFIG_VIDEO_QCOM_IRIS is not set' "$buildRoot/.config"
    readelf -p .modinfo "$buildRoot/venus/venus-core.ko" > "$buildRoot/venus-core.modinfo"
    grep -Fq 'alias=of:N*T*Cqcom,sm8250-venus' "$buildRoot/venus-core.modinfo"
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-venus"
    cp "$buildRoot"/venus/venus-{core,enc,dec}.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-venus/baseline.config"
    cp "$buildRoot/venus/Module.symvers" "$out/share/oneplus8-venus/Module.symvers"
    cp "$buildRoot/Module.symvers" "$out/share/oneplus8-venus/kernel.symvers"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-venus/baseline-kernel"
  ''
  + lib.optionalString h264Level52 ''
    mkdir -p "$out/etc/depmod.d"
    for module in venus-core venus-enc venus-dec; do
      echo "override $module * extra"
    done > "$out/etc/depmod.d/oneplus8-venus.conf"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description =
      if h264Level52 then
        "Exact-kernel Venus modules with capability-based H.264 Level 5.2"
      else
        "Exact-kernel Venus modules with the upstream low-IOVA reservation candidate"
        + lib.optionalString validateControls " and H.264 control validation";
    license = lib.licenses.gpl2Only;
  };
})
