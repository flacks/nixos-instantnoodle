{
  kernel,
  lib,
  python3,
  kmod,
}:

assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-nfc-observe";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
    python3
    kmod
  ];
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    for option in I2C COMMON_CLK QCOM_COMMAND_DB QCOM_RPMH QCOM_CLK_RPMH OF OF_DYNAMIC PM_SLEEP PINCTRL_SM8250 MODULE_UNLOAD; do
      grep -Fxq "CONFIG_$option=y" "$buildRoot/.config"
    done
    grep -Fxq 'CONFIG_NFC_NCI=m' "$buildRoot/.config"
    for option in NFC_NXP_NCI MODVERSIONS TRIM_UNUSED_KSYMS MODULE_SIG; do
      grep -Fxq "# CONFIG_$option is not set" "$buildRoot/.config"
    done
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers Module.symvers
    mkdir observe clock
    cp ${../clock/bb3.h} clock/bb3.h
    cp ${./observe.c} observe/observe.c
    cp ${./combined.c} observe/combined.c
    cp ${./reservation.h} observe/reservation.h
    cp ${./Makefile} observe/Makefile
    python3 -B ${./.}/test.py
    python3 -B ${../clock}/test.py
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/observe" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp Module.symvers ${kernel}/Module.symvers
    reference=${kernel}/lib/modules/${kernel.modDirVersion}/kernel/net/nfc/nci/nci.ko
    modinfo -F vermagic "$reference" > expected.vermagic
    grep -Fq '${kernel.modDirVersion} ' expected.vermagic
    for ko in observe/oneplus8_nfc_{observe,combined}.ko; do
      modinfo -F vermagic "$ko" | cmp expected.vermagic -
      test -z "$(modinfo -F alias "$ko")"
      test -z "$(modinfo -F depends "$ko")"
      python3 -B ${./audit.py} "$ko" Module.symvers
    done

    # Build the protocol separately. There must be no loadable test
    # transport and no way for the observer to call it.
    mkdir packets
    cp ${../exchange.h} packets/exchange.h
    cp ${../i2c-start.c} packets/i2c-start.c
    cp ${../test_i2c.h} packets/test_i2c.h
    cp ${../test_exchange.c} packets/test_exchange.c
    cc -std=c11 -O2 -Wall -Wextra -Werror -UNDEBUG packets/test_exchange.c -o test-exchange
    ./test-exchange
    touch packets/Kbuild
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/packets" i2c-start.o
    nm -u packets/i2c-start.o > imports
    grep -q ' U __i2c_transfer$' imports
    grep -qw __i2c_transfer Module.symvers
    if grep -Eq ' U (i2c_transfer|i2c_transfer_buffer_flags)$' imports; then
      echo "Unexpected second bus lock in packet transport" >&2
      exit 1
    fi
    nm packets/i2c-start.o > symbols
    if grep -E ' (init_module|cleanup_module)$' symbols; then
      echo "Unexpected module entry point in packet transport" >&2
      exit 1
    fi
    test ! -e packets/i2c-start.ko
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    directory="$out/share/oneplus8-nfc-observe"
    modules="$out/lib/modules/${kernel.modDirVersion}/extra"
    mkdir -p "$modules" "$directory/source" "$directory/clock"
    cp observe/oneplus8_nfc_{observe,combined}.ko "$modules/"
    cp .config "$directory/build.config"
    cp ${kernel}/Module.symvers "$directory/kernel.symvers"
    cp observe/{observe.c,combined.c,reservation.h,Makefile} "$directory/source/"
    cp clock/bb3.h "$directory/clock/"
    printf '%s\n' '${kernel}' > "$directory/baseline-kernel"
    modinfo "$modules/oneplus8_nfc_observe.ko" > "$directory/modinfo.txt"
    modinfo "$modules/oneplus8_nfc_combined.ko" > "$directory/combined.txt"
    (cd "$out"; sha256sum lib/modules/${kernel.modDirVersion}/extra/*.ko \
      share/oneplus8-nfc-observe/{baseline-kernel,build.config,kernel.symvers,modinfo.txt,combined.txt,source/*,clock/bb3.h}) \
      > "$directory/SHA256SUMS"
  '';
  dontPatchELF = true;
  dontStrip = true;
  meta = (old.meta or { }) // {
    description = "Development-only OnePlus 8 NFC bus and clock checks for an exact kernel";
    license = lib.licenses.gpl2Only;
  };
})
