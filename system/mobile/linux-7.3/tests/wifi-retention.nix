# Evaluation-only wrapper for a RAM boot. No change to the installed kernel.
kernel:
assert kernel.version == "7.3.7";
assert kernel.features.normalWifiSuspend or false;
kernel.overrideAttrs (old: {
  postPatch = old.postPatch + ''
    patch --fuzz=0 -p1 < ${../patches/ath11k-wifi-retention.patch}
  '';
  postConfigure = old.postConfigure + ''
    for symbol in PCIE_QCOM QCOM_PDC PM_SLEEP GPIOLIB; do
      grep -qx "CONFIG_$symbol=y" "$buildRoot/.config"
    done
    for symbol in ATH11K ATH11K_PCI; do
      grep -qx "CONFIG_$symbol=m" "$buildRoot/.config"
    done
  '';
})
