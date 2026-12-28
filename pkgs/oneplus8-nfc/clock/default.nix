{
  kernel,
  lib,
  python3,
  kmod,
}:

assert kernel.system == "aarch64-linux";
assert kernel.modDirVersion == "7.3.7";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-nfc-clock";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
    python3
    kmod
  ];
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    for option in COMMON_CLK QCOM_COMMAND_DB QCOM_RPMH QCOM_CLK_RPMH OF OF_DYNAMIC PM PM_SLEEP REGULATOR REGULATOR_QCOM_RPMH USB_DWC3_QCOM PINCTRL_SM8250 MODULE_UNLOAD; do
      grep -Fxq "CONFIG_$option=y" "$buildRoot/.config"
    done
    grep -Fxq 'CONFIG_PHY_QCOM_USB_SNPS_FEMTO_V2=m' "$buildRoot/.config"
    grep -Fxq 'CONFIG_NFC_NCI=m' "$buildRoot/.config"
    for option in NFC_NXP_NCI MODVERSIONS TRIM_UNUSED_KSYMS MODULE_SIG MODULE_FORCE_UNLOAD; do
      grep -Fxq "# CONFIG_$option is not set" "$buildRoot/.config"
    done
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers Module.symvers
    mkdir clock
    cp ${./bb3.h} clock/bb3.h
    cp ${./clock.c} clock/clock.c
    cp ${./supply.c} clock/supply.c
    cp ${./Makefile} clock/Makefile
    python3 -B ${./.}/test.py
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/clock" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp Module.symvers ${kernel}/Module.symvers
    reference=${kernel}/lib/modules/${kernel.modDirVersion}/kernel/net/nfc/nci/nci.ko
    modinfo -F vermagic "$reference" > expected.vermagic
    grep -Fq '${kernel.modDirVersion} ' expected.vermagic
    for ko in clock/oneplus8_nfc_{clock,supply}.ko; do
      modinfo -F vermagic "$ko" | cmp expected.vermagic -
      test -z "$(modinfo -F alias "$ko")"
      test -z "$(modinfo -F depends "$ko")"
      python3 -B ${../transport/audit.py} "$ko" Module.symvers
    done
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    directory="$out/share/oneplus8-nfc-clock"
    modules="$out/lib/modules/${kernel.modDirVersion}/extra"
    mkdir -p "$modules" "$directory/source"
    cp clock/oneplus8_nfc_{clock,supply}.ko "$modules/"
    cp .config "$directory/build.config"
    cp ${kernel}/Module.symvers "$directory/kernel.symvers"
    cp clock/clock.c clock/supply.c clock/bb3.h clock/Makefile "$directory/source/"
    printf '%s\n' '${kernel}' > "$directory/baseline-kernel"
    modinfo "$modules/oneplus8_nfc_clock.ko" > "$directory/modinfo.txt"
    modinfo "$modules/oneplus8_nfc_supply.ko" > "$directory/modinfo-supply.txt"
    (cd "$out"; sha256sum lib/modules/${kernel.modDirVersion}/extra/*.ko \
      share/oneplus8-nfc-clock/{baseline-kernel,build.config,kernel.symvers,modinfo*.txt,source/*}) \
      > "$directory/SHA256SUMS"
  '';
  dontPatchELF = true;
  dontStrip = true;
  meta = (old.meta or { }) // {
    description = "Development-only OnePlus 8 NFC clock and supply checks for an exact kernel";
    license = lib.licenses.gpl2Only;
  };
})
