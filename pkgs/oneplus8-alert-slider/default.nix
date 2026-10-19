{
  kernel,
  qcomteeProbe,
  lib,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-alert-slider";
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
    mkdir "$buildRoot/oneplus8-slider"
    cp ${./driver.c} "$buildRoot/oneplus8-slider/driver.c"
    cp ${./core.h} "$buildRoot/oneplus8-slider/core.h"
    printf '%s\n' 'obj-m += oneplus8_alert_slider.o' \
      'oneplus8_alert_slider-y := driver.o' \
      > "$buildRoot/oneplus8-slider/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/oneplus8-slider" modules
    nm -u "$buildRoot/oneplus8-slider/oneplus8_alert_slider.ko" |
      awk '/ U / {print $2}' | sort -u > "$buildRoot/undefined-symbols"
    while read -r symbol; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" ${kernel}/System.map
    done < "$buildRoot/undefined-symbols"
    cc -std=c11 -Wall -Wextra -Werror -I "$buildRoot/oneplus8-slider" \
      ${./test_core.c} -o "$buildRoot/test-slider-core"
    "$buildRoot/test-slider-core"
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-alert-slider"
    cp "$buildRoot/oneplus8-slider/oneplus8_alert_slider.ko" \
      "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-alert-slider/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/oneplus8-alert-slider/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-alert-slider/baseline-kernel"
    install -Dm644 ${./70-oneplus8-alert-slider.rules} \
      "$out/lib/udev/rules.d/70-oneplus8-alert-slider.rules"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Exact-kernel OnePlus 8 IST8801 alert slider input driver";
  };
})
