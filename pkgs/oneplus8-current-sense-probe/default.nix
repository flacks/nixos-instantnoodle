{
  kernel,
  lib,
}:

assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-current-sense-probe";
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers Module.symvers
    mkdir current-sense
    cp ${./probe.c} current-sense/probe.c
    cp ${./transaction.h} current-sense/transaction.h
    cp ${./Makefile} current-sense/Makefile
    "$CC" -std=c11 -Wall -Wextra -Werror -Icurrent-sense \
      ${./transaction-test.c} -o current-sense/transaction-test
    current-sense/transaction-test
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/current-sense" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    directory="$out/share/oneplus8-current-sense"
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$directory"
    cp current-sense/oneplus8_current_sense_probe.ko \
      "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp .config ${kernel}/Module.symvers "$directory/"
    printf '%s\n' '${kernel}' > "$directory/baseline-kernel"
    sha256sum ${./probe.c} ${./transaction.h} ${./transaction-test.c} \
      ${kernel}/build.config ${kernel}/Module.symvers > "$directory/source-identity"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Development-only bounded PM8150B current ADC coupling probe";
    license = lib.licenses.gpl2Only;
  };
})
