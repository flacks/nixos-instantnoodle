"""Exercise actual Qualcomm PCI teardown and PHY acquisition failure paths."""

import os
import shlex
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    signature = source.index(name + "(")
    start = source.rfind("\n", 0, signature) + 1
    return source[start : source.index("\n}", signature) + 2]


def main():
    root = Path(sys.argv[1])
    source = (root / "drivers/pci/controller/dwc/pcie-qcom.c").read_text()
    names = (
        "qcom_pci_free_msi",
        "qcom_pcie_ecam_host_init",
        "qcom_pcie_free_ports",
        "qcom_pcie_remove",
        "qcom_pcie_parse_port",
        "qcom_pcie_parse_legacy_binding",
        "qcom_pcie_2_1_0_ltssm_enable",
        "qcom_pcie_2_3_2_ltssm_enable",
        "qcom_pcie_stop_link",
    )
    try:
        callbacks = "\n\n".join(function(source, name) for name in names)
    except ValueError as error:
        raise SystemExit(
            "FAIL: controller has no complete removal lifecycle"
        ) from error
    # ECAM must exist before MSI cleanup is registered in the devres stack.
    probe = function(source, "qcom_pcie_probe")
    assert (
        probe.index("pci_host_common_ecam_create(")
        < probe.index("qcom_pcie_ecam_host_init(")
        < probe.index("pci_host_probe(")
    )
    ecam_ops = source.split("static const struct pci_ecam_ops pci_qcom_ecam_ops", 1)[
        1
    ].split("};", 1)[0]
    assert ".init" not in ecam_ops
    failure = probe.split("err_pm_runtime_put:", 1)[1]
    assert failure.index("devm_release_action(") < failure.index("pm_runtime_put(")
    harness = Path(__file__).with_suffix(".c").read_text()
    harness = harness.replace("/* DRIVER FUNCTIONS */", callbacks)
    with tempfile.TemporaryDirectory(
        prefix="oneplus8-pcie-", dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm")
    ) as work:
        c = Path(work) / "test.c"
        exe = Path(work) / "test"
        c.write_text(harness)
        subprocess.run(
            [
                os.environ.get("CC", "cc"),
                "-std=gnu11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-parameter",
                "-Wno-unused-function",
                *shlex.split(os.environ.get("CFLAGS", "")),
                str(c),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True, timeout=10)
    print("PASS: actual controller removal, PHY failure and LTSSM callbacks")


if __name__ == "__main__":
    main()
