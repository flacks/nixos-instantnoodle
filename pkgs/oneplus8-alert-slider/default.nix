{
  kernel,
  qcomteeProbe,
  lib,
}:

let
  # The voice kernel ships its exact exports. Base kernels still need the
  # separately built symbol table and its configuration checks.
  direct = (kernel.pname or "") == "linux-oneplus8-voice";
  probe = "${qcomteeProbe}/share/qcomtee-probe";
  exports = if direct then "${kernel}/Module.symvers" else "${probe}/Module.symvers";
in
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-alert-slider";
  # Only prepare this module against the final kernel. Its earlier build
  # stages and their in-tree object checks have already run.
  preBuild = "";
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    ${lib.optionalString (!direct) ''
      cmp "$buildRoot/.config" ${probe}/baseline.config
      test "$(cat ${probe}/baseline-kernel)" = '${kernel}'
    ''}
    test -s ${exports}
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
  '';
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${exports} "$buildRoot/Module.symvers"
    mkdir "$buildRoot/oneplus8-slider"
    cp ${./driver.c} "$buildRoot/oneplus8-slider/driver.c"
    cp ${./core.h} "$buildRoot/oneplus8-slider/core.h"
    printf '%s\n' 'obj-m += oneplus8_alert_slider.o' \
      'oneplus8_alert_slider-y := driver.o' \
      > "$buildRoot/oneplus8-slider/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/oneplus8-slider" modules
    cmp "$buildRoot/Module.symvers" ${exports}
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
