{
  kernel,
  qcomteeProbe,
  lib,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-fingerprint-power";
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
    mkdir "$buildRoot/fingerprint-power"
    cp ${./power.c} "$buildRoot/fingerprint-power/power.c"
    cp ${../oneplus8-fingerprint-lifecycle/board.h} "$buildRoot/fingerprint-power/board.h"
    cp ${./control.h} "$buildRoot/fingerprint-power/control.h"
    printf '%s\n' 'obj-m += oneplus8_fingerprint_power.o' \
      'oneplus8_fingerprint_power-y := power.o' > "$buildRoot/fingerprint-power/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/fingerprint-power" modules
    nm -u "$buildRoot/fingerprint-power/oneplus8_fingerprint_power.ko" |
      awk '/ U / {print $2}' | sort -u > "$buildRoot/undefined-symbols"
    while read -r symbol; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" ${kernel}/System.map
    done < "$buildRoot/undefined-symbols"
    # Only the existing app lookup is needed; commands use the userspace TEE client.
    if grep -E 'qcom_tzmem|arm_smccc|ioremap|request_firmware' "$buildRoot/undefined-symbols"; then
      exit 1
    fi
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" \
      "$out/share/oneplus8-fingerprint-power"
    cp "$buildRoot/fingerprint-power/oneplus8_fingerprint_power.ko" \
      "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-fingerprint-power/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/oneplus8-fingerprint-power/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-fingerprint-power/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Explicit OnePlus 8 G5 sensor power owner for userspace clients";
  };
})
