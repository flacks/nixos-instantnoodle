"""Compile the real opt-in MHI fast PM functions with hardware fault injection."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    signature = source.index(name + "(")
    start = source.rfind("\n", 0, signature) + 1
    return source[start:source.index("\n}", signature) + 2]


root = Path(sys.argv[1])
source = (root / "drivers/bus/mhi/host/pm.c").read_text()
try:
    callbacks = "\n\n".join(function(source, name) for name in (
        "mhi_fast_event_tasklets", "mhi_fast_pending_events",
        "mhi_pm_fast_suspend", "mhi_pm_fast_resume"))
except ValueError:
    raise SystemExit("FAIL: paired host-owned fast suspend/resume is absent")
harness = Path(__file__).with_suffix(".c").read_text().replace("/* CALLBACKS */", callbacks)
with tempfile.TemporaryDirectory(prefix="mhi-fast-", dir=os.environ.get("NIX_BUILD_TOP")) as d:
    c, exe = Path(d)/"test.c", Path(d)/"test"
    c.write_text(harness)
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
    for case in ("m0", "m1", "m2", "pending", "wake-vote", "disabled", "error", "bootstrap", "invalid-state", "already-suspended", "transition-failure", "resume-error", "resume-rddm", "resume-unreadable", "resume-wire-m3", "duplicate-resume"):
        subprocess.run([str(exe), case], check=True, timeout=5)
print("PASS: 16 real fast-MHI PM cases; no wire M3, balanced tasklets, failure fencing")

# The child late callback must preserve IPCR even though hardware never enters M3.
source = (root / "net/qrtr/mhi.c").read_text()
start = source.index("struct qrtr_mhi_dev {")
context = source[start:source.index("\n};", start)+3]
callbacks = "\n\n".join(function(source, name) for name in (
    "qcom_mhi_qrtr_pm_suspend_late", "qcom_mhi_qrtr_pm_resume_early"))
harness = Path(__file__).with_name("mhi-fast-qrtr.c").read_text()
harness = harness.replace("/* REAL DEVICE CONTEXT */", context).replace("/* REAL PM CALLBACKS */", callbacks)
with tempfile.TemporaryDirectory(prefix="mhi-fast-qrtr-", dir=os.environ.get("NIX_BUILD_TOP")) as d:
    c, exe = Path(d)/"test.c", Path(d)/"test"
    c.write_text(harness)
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
    for case in ("fast-retained", "retained-m3", "retained-m0", "retained-inaccessible", "stopped-m0", "stopped-m3", "prepare-failure-retry", "queue-failure-retry", "repeated-cycles", "separate-devices"):
        subprocess.run([str(exe), case], check=True, timeout=5)
