{
  kernel,
  lib,
  python3,
  kmod,
}:

assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-pcie-wake-probe";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 kmod ];
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    grep -qx 'CONFIG_PM_SLEEP=y' "$buildRoot/.config"
    grep -qx 'CONFIG_PM_SLEEP_DEBUG=y' "$buildRoot/.config"
    grep -qx 'CONFIG_PINCTRL_SM8250=y' "$buildRoot/.config"
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_MODULE_SIG is not set' "$buildRoot/.config"
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers Module.symvers
    mkdir wake-probe
    cp ${./probe.c} wake-probe/probe.c
    cp ${./Makefile} wake-probe/Makefile
    python3 -B ${./.}/test.py
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/wake-probe" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
    modinfo -F vermagic wake-probe/oneplus8_pcie_wake_probe.ko \
      | grep '^${kernel.modDirVersion} '
    python3 -B ${./audit.py} wake-probe/oneplus8_pcie_wake_probe.ko Module.symvers
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    directory="$out/share/oneplus8-pcie-wake-probe"
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$directory/source"
    cp wake-probe/oneplus8_pcie_wake_probe.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp .config "$directory/build.config"
    cp ${kernel}/Module.symvers "$directory/kernel.symvers"
    cp ${./probe.c} "$directory/source/probe.c"
    cp ${./Makefile} "$directory/source/Makefile"
    printf '%s\n' '${kernel}' > "$directory/baseline-kernel"
    modinfo "$out/lib/modules/${kernel.modDirVersion}/extra/oneplus8_pcie_wake_probe.ko" \
      > "$directory/modinfo.txt"
    (cd "$out"; sha256sum lib/modules/${kernel.modDirVersion}/extra/*.ko \
      share/oneplus8-pcie-wake-probe/build.config \
      share/oneplus8-pcie-wake-probe/kernel.symvers \
      share/oneplus8-pcie-wake-probe/source/*) > "$directory/SHA256SUMS"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Development-only input-only PCIe WAKE# adapter for an exact OnePlus 8 kernel";
    license = lib.licenses.gpl2Only;
  };
})
