"""Exercise the actual opt-in Qcom PM coordinator with explicit hardware peers."""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"(?m)^static [^\n]+\b" + name + r"\(", source)
    if not match:
        return ""
    return source[match.start():source.index("\n}", match.end()) + 2]


root = Path(sys.argv[1])
source = (root / "drivers/pci/controller/dwc/pcie-qcom.c").read_text()
names = ("qcom_pcie_wifi_root_d3_test", "qcom_pcie_wifi_d3cold_test",
         "qcom_pcie_wifi_endpoint_ready", "qcom_pcie_wifi_suspend",
         "qcom_pcie_wifi_resume", "qcom_pcie_fast_link_on",
         "qcom_pcie_suspend_noirq", "qcom_pcie_resume_noirq")
actual = "\n\n".join(function(source, name) for name in names)
fixture = Path(__file__).with_suffix(".c").read_text().replace("/* ACTUAL FUNCTIONS */", actual)
with tempfile.TemporaryDirectory(prefix="wifi-d3cold-", dir=os.environ.get("NIX_BUILD_TOP")) as tmp:
    c, exe = Path(tmp) / "test.c", Path(tmp) / "test"
    c.write_text(fixture)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
