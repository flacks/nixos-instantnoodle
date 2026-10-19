{
  kernel,
  qcomteeProbe,
  lib,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-fingerprint-lifecycle";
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
    mkdir "$buildRoot/fingerprint-lifecycle"
    cp ${./lifecycle.c} "$buildRoot/fingerprint-lifecycle/lifecycle.c"
    cp ${./board.h} "$buildRoot/fingerprint-lifecycle/board.h"
    printf '%s\n' 'obj-m += oneplus8_fingerprint_lifecycle.o' \
      'oneplus8_fingerprint_lifecycle-y := lifecycle.o' > "$buildRoot/fingerprint-lifecycle/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/fingerprint-lifecycle" modules
    nm -u "$buildRoot/fingerprint-lifecycle/oneplus8_fingerprint_lifecycle.ko" |
      awk '/ U / {print $2}' | sort -u > "$buildRoot/undefined-symbols"
    while read -r symbol; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" ${kernel}/System.map
    done < "$buildRoot/undefined-symbols"
    # No firmware, TEE, direct secure calls, or arbitrary MMIO in this probe.
    if grep -E 'qcom_scm|qcom_tzmem|arm_smccc|ioremap|request_firmware' "$buildRoot/undefined-symbols"; then
      exit 1
    fi
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" \
      "$out/share/oneplus8-fingerprint-lifecycle"
    cp "$buildRoot/fingerprint-lifecycle/oneplus8_fingerprint_lifecycle.ko" \
      "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-fingerprint-lifecycle/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/oneplus8-fingerprint-lifecycle/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-fingerprint-lifecycle/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Exact-kernel OnePlus 8 Goodix strap and bounded power-cycle diagnostic";
  };
})
