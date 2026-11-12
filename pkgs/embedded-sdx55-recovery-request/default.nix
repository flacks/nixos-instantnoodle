{
  kernel,
  lib,
  python3,
  kmod,
  binutils,
}:
assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-recovery-request";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
    python3
    kmod
    binutils
  ];
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    grep -qx 'CONFIG_MODULES=y' "$buildRoot/.config"
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_MODULE_SIG is not set' "$buildRoot/.config"
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers Module.symvers
    mkdir recovery-request
    cp ${./request.c} recovery-request/request.c
    cp ${./test_request.py} recovery-request/test_request.py
    cp ${./Makefile} recovery-request/Makefile
    python3 -B recovery-request/test_request.py
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KBUILD_MODPOST_WARN= M="$PWD/recovery-request" modules
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp Module.symvers ${kernel}/Module.symvers
    python3 -B ${./verify_module.py} recovery-request/oneplus8_recovery_request.ko \
      ${kernel}/lib/modules/${kernel.modDirVersion}/kernel/drivers/bus/mhi/host/mhi.ko \
      > recovery-request/identity.json
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-recovery-request"
    cp recovery-request/oneplus8_recovery_request.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp recovery-request/identity.json .config "$out/share/oneplus8-recovery-request/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-recovery-request/baseline-kernel"
    sha256sum ${kernel}/build.config ${kernel}/Module.symvers \
      > "$out/share/oneplus8-recovery-request/baseline-hashes"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Optional one-shot generation-bound modem recovery test request";
    license = lib.licenses.gpl2Only;
  };
})
