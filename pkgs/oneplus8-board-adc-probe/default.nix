{
  kernel,
  lib,
  python3,
}:

assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-board-adc-probe";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
  # Compare directly to the deployed kernel, avoiding a full base-kernel rebuild.
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    grep -qx 'CONFIG_QCOM_SPMI_ADC5=m' "$buildRoot/.config"
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers Module.symvers
    mkdir board-probe
    cp ${./probe.c} board-probe/probe.c
    cp ${./transaction.h} board-probe/transaction.h
    cp ${./Makefile} board-probe/Makefile
    python3 -B ${./extract-layout.py} \
      ../drivers/iio/adc/qcom-spmi-adc5.c board-probe/adc5-layout.h
    "$CC" -std=c11 -Wall -Wextra -Werror -Iboard-probe \
      ${./transaction-test.c} -o board-probe/transaction-test
    board-probe/transaction-test
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/board-probe" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-board-adc"
    cp board-probe/oneplus8_board_adc.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp board-probe/adc5-layout.h .config "$out/share/oneplus8-board-adc/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-board-adc/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Development-only OnePlus 8 board-ID ADC sampler for an exact kernel";
    license = lib.licenses.gpl2Only;
  };
})
