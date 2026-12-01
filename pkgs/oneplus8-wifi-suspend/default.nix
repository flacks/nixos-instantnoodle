# Preserve the qualified normal-binding Wi-Fi sleep layer after modem recovery.
{
  kernel,
  lib,
  python3,
  buildPackages,
}:
let
  release = import ../../system/mobile/linux-7.3 { version = kernel.version; inherit lib buildPackages; };
  patches = release.patches [
    ../../system/mobile/patches/qcom-pcie-wifi-root-d3-test.patch
    ../../system/mobile/patches/ath11k-oneplus8-strict-suspend.patch
    ../../system/mobile/patches/ath11k-oneplus8-resume-error.patch
    ../../system/mobile/patches/dwc-msi-quiesce.patch
    ../../system/mobile/patches/dwc-config-quiesce.patch
    ../../system/mobile/patches/pci-host-common-d3cold.patch
    ../../system/mobile/patches/qcom-pcie-wifi-normal-d3cold.patch
  ];
  tests = release.fixtures ../../system/mobile/linux-7.3/tests/wifi-suspend.patch (builtins.path {
    path = ../../system/mobile/tests;
    name = "oneplus8-wifi-suspend-tests";
    filter =
      path: type:
      type == "directory"
      || lib.elem (baseNameOf path) (
        lib.concatMap
          (name: [
            "${name}.py"
            "${name}.c"
          ])
          [
            "qcom-pcie-wifi-root-d3"
            "qcom-pcie-wifi-d3cold"
            "dwc-strict-d3cold"
            "qcom-wifi-power-lifecycle"
            "ath11k-strict-suspend"
            "ath11k-resume-error"
            "dwc-msi-quiesce"
            "dwc-config-quiesce"
          ]
      );
  });
in
assert kernel.system == "aarch64-linux";
assert kernel.features.wwanCloseOwnership or false;
assert !(kernel.features.normalWifiSuspend or false);
kernel.overrideAttrs (old: {
  passthru = (old.passthru or { }) // {
    features = (old.passthru.features or { }) // {
      normalWifiSuspend = true;
    };
  };
  postPatch =
    (old.postPatch or "")
    + lib.concatMapStrings (patch: ''
      patch --fuzz=0 -p1 < ${patch}
    '') patches
    + ''
        printf '\n&pcie0 { oneplus,wifi-root-d3-test; oneplus,wifi-d3cold-test; };\n&pcieport0 { wifi@0 { oneplus,strict-s2idle-suspend; }; };\n' >> arch/arm64/boot/dts/qcom/sm8250-oneplus-instantnoodle.dts
      CC=${buildPackages.stdenv.cc}/bin/cc ${python3}/bin/python3 -B ${tests}/qcom-pcie-wifi-d3cold.py "$PWD"
      CC=${buildPackages.stdenv.cc}/bin/cc ${python3}/bin/python3 -B ${tests}/dwc-strict-d3cold.py "$PWD"
      CC=${buildPackages.stdenv.cc}/bin/cc ${python3}/bin/python3 -B ${tests}/qcom-wifi-power-lifecycle.py "$PWD"
        CC=${buildPackages.stdenv.cc}/bin/cc ${python3}/bin/python3 -B ${tests}/ath11k-strict-suspend.py "$PWD" --require-candidate
        CC=${buildPackages.stdenv.cc}/bin/cc ${python3}/bin/python3 -B ${tests}/ath11k-resume-error.py "$PWD" --require-candidate
        CC=${buildPackages.stdenv.cc}/bin/cc ${python3}/bin/python3 -B ${tests}/dwc-msi-quiesce.py "$PWD"
        CC=${buildPackages.stdenv.cc}/bin/cc ${python3}/bin/python3 -B ${tests}/dwc-config-quiesce.py "$PWD" --pci-source "$PWD/drivers/pci/access.c"
    '';
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    grep -qx 'CONFIG_PCIE_QCOM=y' "$buildRoot/.config"
    grep -qx 'CONFIG_CRYPTO_LIB_SHA256=y' "$buildRoot/.config"
    grep -qx 'CONFIG_TREE_SRCU=y' "$buildRoot/.config"
  '';
})
