{
  kernel,
  qcomteeProbe,
  lib,
}:

# Manually loaded diagnostic; never included in a phone's boot configuration.
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-fingerprint-lookup";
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
    mkdir "$buildRoot/fingerprint-lookup"
    cp ${./lookup.c} "$buildRoot/fingerprint-lookup/lookup.c"
    printf '%s\n' 'obj-m += oneplus8_fingerprint_lookup.o' \
      'oneplus8_fingerprint_lookup-y := lookup.o' > "$buildRoot/fingerprint-lookup/Makefile"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$buildRoot/fingerprint-lookup" modules
    nm -u "$buildRoot/fingerprint-lookup/oneplus8_fingerprint_lookup.ko" |
      awk '/ U / {print $2}' | sort -u > "$buildRoot/undefined-symbols"
    while read -r symbol; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" ${kernel}/System.map
    done < "$buildRoot/undefined-symbols"
    # This diagnostic must not acquire an app-command or loading dependency.
    grep '^qcom_' "$buildRoot/undefined-symbols" > "$buildRoot/scm-symbols"
    printf '%s\n' qcom_scm_qseecom_app_get_id > "$buildRoot/expected-scm-symbols"
    cmp "$buildRoot/scm-symbols" "$buildRoot/expected-scm-symbols"
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" \
      "$out/share/oneplus8-fingerprint-lookup"
    cp "$buildRoot/fingerprint-lookup/oneplus8_fingerprint_lookup.ko" \
      "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp "$buildRoot/.config" "$out/share/oneplus8-fingerprint-lookup/baseline.config"
    cp "$buildRoot/undefined-symbols" "$out/share/oneplus8-fingerprint-lookup/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-fingerprint-lookup/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Exact-kernel lookup-only OnePlus 8 Goodix trusted-app diagnostic";
  };
})
