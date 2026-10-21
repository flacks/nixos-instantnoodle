"""Exercise actual retained-link PM callbacks independently of wake diagnostics."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    start = source.rfind("\n", 0, source.index(name + "(")) + 1
    return source[start:source.index("\n}", start) + 2]


source = (Path(sys.argv[1]) / "drivers/pci/controller/dwc/pcie-qcom.c").read_text()
callbacks = "\n\n".join(function(source, n) for n in (
    "qcom_pcie_fast_link_on", "qcom_pcie_suspend_noirq", "qcom_pcie_resume_noirq"))
fixture = Path(__file__).with_suffix(".c").read_text().replace("/* CALLBACKS */", callbacks)
# When the optional snapshot patch is also present, observe calls separately.
if "qcom_pcie_wake_snapshot(" in callbacks:
    fixture = fixture.replace("/* OPTIONAL SNAPSHOT */", """
static void qcom_pcie_wake_snapshot(struct qcom_pcie *p, const char *s, bool r)
{ (void)p; (void)s; (void)r; snapshots++; }
""")
with tempfile.TemporaryDirectory(prefix="qcom-fast-sleep-", dir=os.environ.get("NIX_BUILD_TOP")) as tmp:
    c, exe = Path(tmp) / "test.c", Path(tmp) / "test"
    c.write_text(fixture)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
