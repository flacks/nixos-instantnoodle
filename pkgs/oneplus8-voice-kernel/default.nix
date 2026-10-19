{ kernel, lib }:

# Combine the qualified QRTR transport with the voice kernel. This is a boot
# artifact: replacing QRTR or its APR clients on a live phone is not supported.
assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "linux-oneplus8-voice";
  postPatch = (old.postPatch or "") + ''
    patch -p1 --fuzz=0 < ${../qrtr-direct-announce/remote-server-announce.patch}
    patch -p1 --fuzz=0 < ${../qrtr-direct-announce/receive-metadata.patch}
    patch -p1 --fuzz=0 < ${../qrtr-direct-announce/named-data.patch}
  '';
  preBuild = (old.preBuild or "") + ''
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror net/qrtr/af_qrtr.o net/qrtr/ns.o
  '';
  postInstall = (old.postInstall or "") + ''
    grep -qx 'CONFIG_SND_SOC_QDSP6_Q6VOICE=m' "$buildRoot/.config"
    grep -qx 'CONFIG_SND_SOC_QDSP6_Q6VOICE_DAI=m' "$buildRoot/.config"
    grep -qx 'CONFIG_QRTR=m' "$buildRoot/.config"
    test -s "$buildRoot/Module.symvers"
    # Preserve actual built-in AND modular exports for the small voice helper
    # modules. Rebuilding vmlinux solely to recover this table is unnecessary.
    # No source tree, headers, compiler or development tools enter the closure.
    install -Dm644 "$buildRoot/Module.symvers" "$out/Module.symvers"
    for symbol in q6voice_calibration_register q6voice_calibration_unregister; do
      awk -v symbol="$symbol" '
        $2 == symbol && $3 == "sound/soc/qcom/qdsp6/q6voice" { found = 1 }
        END { exit !found }
      ' "$out/Module.symvers"
    done
    mkdir -p "$out/share/qrtr-announce"
    cp ../net/qrtr/af_qrtr.c "$out/share/qrtr-announce/"
  '';
})
