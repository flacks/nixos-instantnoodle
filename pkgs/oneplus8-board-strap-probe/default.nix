{
  kernel,
  lib,
  python3,
}:

assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-board-strap-probe";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    grep -qx 'CONFIG_PINCTRL_QCOM_SPMI_PMIC=y' "$buildRoot/.config"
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
    python3 -B ${./extract-layout.py} ../ board-probe/gpio-layout.h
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
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-board-strap"
    cp board-probe/oneplus8_board_strap.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp board-probe/gpio-layout.h .config "$out/share/oneplus8-board-strap/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-board-strap/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Development-only OnePlus 8 board strap sampler for an exact kernel";
    license = lib.licenses.gpl2Only;
  };
})
