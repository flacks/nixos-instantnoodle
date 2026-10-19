{
  kernel,
  kernelDevkit,
  namedData ? false,
}:

# Diagnostic only. QRTR is a shared core: install in the initrd and reboot;
# never unload it while remote processors or their local clients are active.
assert kernel.system == "aarch64-linux";
assert builtins.any (flag: builtins.match ".*ccache-links-wrapper.*" flag != null) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname =
    if namedData then "oneplus8-qrtr-named-data-diagnostic" else "oneplus8-qrtr-direct-announce";
  patches =
    old.patches
    ++ [ ./remote-server-announce.patch ]
    ++ (
      if namedData then
        [
          ./receive-metadata.patch
          ./named-data.patch
        ]
      else
        [ ]
    );
  postConfigure = (old.postConfigure or "") + ''
    test "$(cat ${kernelDevkit}/baseline-kernel)" = '${kernel}'
    cmp "$buildRoot/.config" ${kernel}/build.config
    cmp "$buildRoot/.config" ${kernelDevkit}/.config
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
    grep -qx 'CONFIG_QRTR=m' "$buildRoot/.config"
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    awk '$3 != "net/qrtr/qrtr"' ${kernelDevkit}/Module.symvers > Module.symvers
    mkdir qrtr-announce
    cp ../net/qrtr/{af_qrtr.c,ns.c,qrtr.h} qrtr-announce/
    printf '%s\n' 'obj-m += qrtr.o' 'qrtr-y := af_qrtr.o ns.o' > qrtr-announce/Makefile
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/qrtr-announce" modules
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/qrtr-announce"
    cp qrtr-announce/qrtr.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp qrtr-announce/Module.symvers .config "$out/share/qrtr-announce/"
    cp qrtr-announce/{af_qrtr.c,ns.c,qrtr.h} "$out/share/qrtr-announce/"
    printf '%s\n' '${kernel}' > "$out/share/qrtr-announce/baseline-kernel"
  '';
  dontPatchELF = true;
})
