{
  kernel,
  qcomteeProbe,
  lib,
  development ? true,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "aw8697-haptics" + lib.optionalString development "-development";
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
    mkdir "$buildRoot/aw8697"
    cp ${./driver.c} "$buildRoot/aw8697/driver.c"
    cp ${./core.h} "$buildRoot/aw8697/core.h"
    printf '%s\n' 'obj-m += aw8697_haptics.o' 'aw8697_haptics-y := driver.o' \
      > "$buildRoot/aw8697/Makefile"
    ${lib.optionalString development ''
      cp ${./canary.c} "$buildRoot/aw8697/canary.c"
      printf '%s\n' 'obj-m += oneplus8_aw8697_canary.o' \
        'oneplus8_aw8697_canary-y := canary.o' >> "$buildRoot/aw8697/Makefile"
    ''}
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/aw8697" modules
    nm -u "$buildRoot/aw8697/"*.ko | awk '/ U / {print $2}' | sort -u > "$buildRoot/undefined-symbols"
    while read -r symbol; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" ${kernel}/System.map
    done < "$buildRoot/undefined-symbols"
    cc -std=c11 -Wall -Wextra -Werror -I "$buildRoot/aw8697" \
      ${./test_core.c} -o "$buildRoot/test-core"
    "$buildRoot/test-core"
    ${lib.optionalString development ''
      cc -Wall -Wextra -Werror ${./pulse.c} -o "$buildRoot/aw8697-pulse"
    ''}
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/aw8697-haptics"
    cp "$buildRoot/aw8697/"*.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/aw8697-haptics/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/aw8697-haptics/"
    printf '%s\n' '${kernel}' > "$out/share/aw8697-haptics/baseline-kernel"
    ${lib.optionalString development ''
      install -Dm755 "$buildRoot/aw8697-pulse" "$out/bin/aw8697-pulse"
    ''}
    install -Dm644 ${./70-aw8697-haptics.rules} "$out/lib/udev/rules.d/70-aw8697-haptics.rules"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description =
      "Exact-kernel AW8697 driver" + lib.optionalString development " and manual OnePlus 8 fixture";
  };
})
