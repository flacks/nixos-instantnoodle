{
  kernel,
  qcomteeProbe,
  lib,
}:
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "qseecom-key-release";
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
    mkdir "$buildRoot/release"
    cp ${./release.c} "$buildRoot/release/release.c"
    cp ${./protocol.h} "$buildRoot/release/protocol.h"
    printf '%s\n' 'obj-m += qseecom_key_release.o' \
      'qseecom_key_release-y := release.o' > "$buildRoot/release/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/release" modules
    nm -u "$buildRoot/release/qseecom_key_release.ko" | awk '{print $2}' > "$buildRoot/undefined-symbols"
    while read -r symbol; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" ${kernel}/System.map
    done < "$buildRoot/undefined-symbols"
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/key-release"
    cp "$buildRoot/release/qseecom_key_release.ko" "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/key-release/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/key-release/"
    printf '%s\n' '${kernel}' > "$out/share/key-release/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Opt-in OnePlus 8 Keymaster envelope release module";
  };
})
