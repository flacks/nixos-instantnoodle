"""Real IRQ handlers: pending fast-sleep events request a hard system wake."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    signature = source.index(name + "(")
    start = source.rfind("\n", 0, signature) + 1
    return source[start:source.index("\n}", signature) + 2]


source = (Path(sys.argv[1])/"drivers/bus/mhi/host/main.c").read_text()
try:
    callbacks = "\n\n".join(function(source, name) for name in (
        "mhi_fast_resume_pending", "mhi_irq_handler", "mhi_intvec_handler"))
except ValueError:
    raise SystemExit("FAIL: fast pending-event hard wake is absent")
for name in ("mhi_process_ctrl_ev_ring", "mhi_process_data_event_ring"):
    fn = function(source, name)
    assert fn.index("mhi_fast_resume_pending(") < fn.index("while (dev_rp != local_rp"), name
    assert "dev_rp != local_rp && mhi_fast_resume_pending(" in fn, name
harness = Path(__file__).with_suffix(".c").read_text().replace("/* CALLBACKS */", callbacks)
with tempfile.TemporaryDirectory(prefix="mhi-fast-wake-", dir=os.environ.get("NIX_BUILD_TOP")) as d:
    c, exe = Path(d)/"test.c", Path(d)/"test"
    c.write_text(harness)
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
