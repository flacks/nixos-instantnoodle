{ kernel, lib }:

# Build the in-tree driver against the production kernel's exact configuration
# and exports. This is a manually loaded development artifact, not a boot kernel
# or an automatically enabled service. No firmware or trusted apps are supplied.
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "qcomtee-probe-module";

  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    cp "$buildRoot/.config" "$buildRoot/baseline.config"
    scripts/config --file "$buildRoot/.config" --module QCOMTEE
    make $makeFlags "''${makeFlagsArray[@]}" olddefconfig
    # Refuse implicit dependency changes that would invalidate a live module
    # test against the already booted kernel.
    sed 's/^# CONFIG_QCOMTEE is not set$/CONFIG_QCOMTEE=m/' \
      "$buildRoot/baseline.config" > "$buildRoot/expected.config"
    cmp "$buildRoot/expected.config" "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
  '';

  # Build the real kernel exports, then only this module. A global "modules"
  # target needlessly builds every optional driver in the broad ARM config.
  # Single-module modpost consumes vmlinux.o and produces real Module.symvers;
  # no missing-export warnings or ABI checks are suppressed.
  buildFlags = [ "vmlinux" ];
  # Parent kernel hooks can require unrelated modules; run only our build checks.
  postBuild = ''
    test -s vmlinux.o
    test -s vmlinux.symvers
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      drivers/tee/qcomtee/qcomtee.ko
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    runHook preInstall
    test -s drivers/tee/qcomtee/qcomtee.ko
    test -s Module.symvers
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/qcomtee-probe"
    cp drivers/tee/qcomtee/qcomtee.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp .config baseline.config Module.symvers "$out/share/qcomtee-probe/"
    printf '%s\n' '${kernel}' > "$out/share/qcomtee-probe/baseline-kernel"
    runHook postInstall
  '';

  meta = (old.meta or { }) // {
    description = "Temporary upstream QTEE module for the exact Mobile NixOS kernel";
  };
})
