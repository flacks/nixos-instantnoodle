{
  kernel,
  qcomteeProbe,
  lib,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-fingerprint-app-probe";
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
    mkdir "$buildRoot/fingerprint-app-probe"
    cp ${./probe.c} "$buildRoot/fingerprint-app-probe/probe.c"
    cp ${../oneplus8-fingerprint-lifecycle/board.h} "$buildRoot/fingerprint-app-probe/board.h"
    printf '%s\n' 'obj-m += oneplus8_fingerprint_app_probe.o' \
      'oneplus8_fingerprint_app_probe-y := probe.o' > "$buildRoot/fingerprint-app-probe/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/fingerprint-app-probe" modules
    nm -u "$buildRoot/fingerprint-app-probe/oneplus8_fingerprint_app_probe.ko" |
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
      "$out/share/oneplus8-fingerprint-app-probe"
    cp "$buildRoot/fingerprint-app-probe/oneplus8_fingerprint_app_probe.ko" \
      "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-fingerprint-app-probe/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/oneplus8-fingerprint-app-probe/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-fingerprint-app-probe/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Manual OnePlus 8 G5 sensor, algorithm initialization and frame-read diagnostic";
  };
})
