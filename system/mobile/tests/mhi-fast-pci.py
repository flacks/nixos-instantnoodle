"""Execute actual system-PM callbacks; fault-inject PCI/core preparation."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    signature = source.index(name + "(")
    start = source.rfind("\n", 0, signature) + 1
    return source[start:source.index("\n}", signature) + 2]


source = (Path(sys.argv[1])/"drivers/bus/mhi/host/pci_generic.c").read_text()
try:
    callbacks = "\n\n".join(function(source, name) for name in (
        "mhi_pci_fast_link_on", "mhi_pci_fast_restore_workers", "mhi_pci_fast_suspend",
        "mhi_pci_fast_resume", "mhi_pci_suspend", "mhi_pci_resume"))
except ValueError:
    raise SystemExit("FAIL: paired PCI D0 fast-link-on callbacks are absent")
harness = Path(__file__).with_suffix(".c").read_text().replace("/* CALLBACKS */", callbacks)
with tempfile.TemporaryDirectory(prefix="mhi-fast-pci-", dir=os.environ.get("NIX_BUILD_TOP")) as d:
    c, exe = Path(d)/"test.c", Path(d)/"test"
    c.write_text(harness)
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", str(c), "-o", str(exe)], check=True)
    for case in ("success", "off", "other-machine", "other-modem", "mem", "no-parent", "not-started", "bootstrap", "inaccessible", "save-failure", "fast-busy", "no-workers", "no-poll", "no-timer", "resume-failure", "resume-inaccessible", "normal-failure", "already-suspended"):
        subprocess.run([str(exe), case], check=True, timeout=5)
print("PASS: 18 real PCI system-PM scope, D0, failure rollback and resume-recovery cases")
