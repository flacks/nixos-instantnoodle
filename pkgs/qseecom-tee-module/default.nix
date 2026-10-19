{
  kernel,
  qcomteeProbe,
  lib,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "qseecom-tee-module";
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
    mkdir "$buildRoot/qseecom-tee-module"
    cp ${./core.c} "$buildRoot/qseecom-tee-module/core.c"
    cp ${./image.c} "$buildRoot/qseecom-tee-module/image.c"
    printf '%s\n' 'obj-m += qseecom_checked_tee.o' \
      'qseecom_checked_tee-y := core.o' > "$buildRoot/qseecom-tee-module/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/qseecom-tee-module" modules
    nm -u "$buildRoot/qseecom-tee-module/qseecom_checked_tee.ko" |
      awk '/ U / {print $2}' | sort -u > "$buildRoot/undefined-symbols"
    while read -r symbol; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" ${kernel}/System.map
    done < "$buildRoot/undefined-symbols"
    if grep -E 'arm_smccc|ioremap' "$buildRoot/undefined-symbols"; then
      exit 1
    fi
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" \
      "$out/share/qseecom-tee-module"
    cp "$buildRoot/qseecom-tee-module/qseecom_checked_tee.ko" \
      "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/qseecom-tee-module/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/qseecom-tee-module/"
    printf '%s\n' '${kernel}' > "$out/share/qseecom-tee-module/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Manual checked QSEECOM TEE client and filesystem bridge";
  };
})
