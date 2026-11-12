"""Test the actual strict DWC pair; original suspend is the behavioral baseline."""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile


def function(source, name):
    m = re.search(r"(?m)^(?:static )?int " + name + r"\(", source)
    if not m:
        return None
    return source[m.start():source.index("\n}", m.end()) + 2]


source = (Path(sys.argv[1]) / "drivers/pci/controller/dwc/pcie-designware-host.c").read_text()
suspend = function(source, "dw_pcie_suspend_noirq_strict")
resume = function(source, "dw_pcie_resume_noirq_strict")
if suspend is None:
    suspend = function(source, "dw_pcie_suspend_noirq").replace("dw_pcie_suspend_noirq(", "dw_pcie_suspend_noirq_strict(")
if resume is None:
    resume = function(source, "dw_pcie_resume_noirq").replace("dw_pcie_resume_noirq(", "dw_pcie_resume_noirq_strict(")
fixture = Path(__file__).with_suffix(".c").read_text().replace("/* ACTUAL FUNCTIONS */", suspend + "\n\n" + resume)
with tempfile.TemporaryDirectory(prefix="dwc-strict-", dir=os.environ.get("NIX_BUILD_TOP")) as tmp:
    c, exe = Path(tmp) / "test.c", Path(tmp) / "test"
    c.write_text(fixture)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
