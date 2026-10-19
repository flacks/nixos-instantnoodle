{
  kernel,
  qcomteeProbe,
  lib,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "qseecom-keymaster-lookup";
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp "$buildRoot/.config" ${qcomteeProbe}/share/qcomtee-probe/baseline.config
    test "$(cat ${qcomteeProbe}/share/qcomtee-probe/baseline-kernel)" = '${kernel}'
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
  '';

  # Reuse actual exports from the exact-kernel QTEE diagnostic build. Preparing
  # headers and building this external module avoids recompiling vmlinux.
  buildFlags = [ "modules_prepare" ];
  postBuild = (old.postBuild or "") + ''
    cp ${qcomteeProbe}/share/qcomtee-probe/Module.symvers "$buildRoot/Module.symvers"
    mkdir "$buildRoot/lookup"
    cp ${./lookup.c} "$buildRoot/lookup/lookup.c"
    printf '%s\n' 'obj-m += qseecom_keymaster_lookup.o' \
      'qseecom_keymaster_lookup-y := lookup.o' > "$buildRoot/lookup/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      M="$buildRoot/lookup" modules
    # QTEE's added exports must not hide a dependency absent from the live
    # production kernel. Check every undefined symbol against that kernel.
    nm -u "$buildRoot/lookup/qseecom_keymaster_lookup.ko" | awk '{print $2}' > "$buildRoot/undefined-symbols"
    while read -r symbol; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" ${kernel}/System.map
    done < "$buildRoot/undefined-symbols"
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    runHook preInstall
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/keymaster-lookup"
    cp "$buildRoot/lookup/qseecom_keymaster_lookup.ko" "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/keymaster-lookup/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/keymaster-lookup/"
    printf '%s\n' '${kernel}' > "$out/share/keymaster-lookup/baseline-kernel"
    runHook postInstall
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Opt-in Keymaster protocol diagnostics for OnePlus 8";
  };
})
