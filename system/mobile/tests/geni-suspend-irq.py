"""Exercise GENI suspend with actual serial-core ordering and a pending IRQ."""

import hashlib
import os
import re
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
    geni = (root / "drivers/tty/serial/qcom_geni_serial.c").read_text()
    core = (root / "drivers/tty/serial/serial_core.c").read_text()
    isr = function(geni, "qcom_geni_serial_isr")
    if "if (uport->suspended)\n\t\treturn IRQ_NONE;" not in isr:
        raise SystemExit("Reassess the ISR contract before using this fixture")
    harness = Path(__file__).with_suffix(".c").read_text()
    # Ignore forward declarations when locating the complete implementations.
    for marker, source, name in (
        ("REAL CORE SUSPEND", core, "uart_suspend_port"),
        ("REAL CORE RESUME", core, "uart_resume_port"),
        ("REAL GENI PM", geni, "qcom_geni_serial_pm"),
        ("REAL GENI RESUME", geni, "qcom_geni_serial_resume"),
        ("REAL GENI SUSPEND", geni, "qcom_geni_serial_suspend"),
        ("REAL GENI SHUTDOWN", geni, "qcom_geni_serial_shutdown"),
        ("REAL GENI STARTUP", geni, "qcom_geni_serial_startup"),
    ):
        harness = harness.replace("/* " + marker + " */", function(source, name))
    runtime = (root / "drivers/base/power/runtime.c").read_text()
    for name in ("pm_runtime_force_suspend", "pm_runtime_force_resume", "pm_runtime_need_not_resume"):
        # Search an actual definition, not a documentation mention.
        match = re.search(r"^(?:int|bool) " + name + r"\(struct device \*dev\)\n\{", runtime, re.M)
        if not match:
            raise SystemExit("Missing runtime PM definition: " + name)
        definition = runtime[match.start():runtime.index("\n}", match.end()) + 2]
        harness = harness.replace("/* REAL " + name + " */", definition)
    cases = ("pending-tx", "pending-rx", "pending-drain", "repeat",
             "wakeup", "uninitialized", "console", "console-kept-awake",
             "already-masked", "initial-setup")
    if "--system-sleep" in sys.argv[2:]:
        cases += ("busy-child", "busy-usage", "already-runtime-suspended",
                  "force-suspend-error", "force-resume-error", "system-repeat",
                  "wakeup-resources", "console-live-resources", "console-sleep-resources",
                  "runtime-idle", "one-pm-reference", "console-suspend-error")
    with tempfile.TemporaryDirectory(prefix="geni-irq-", dir=os.environ.get("NIX_BUILD_TOP", "/tmp")) as work:
        c, exe = Path(work) / "test.c", Path(work) / "test"
        c.write_text(harness)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", str(c), "-o", str(exe)], check=True)
        failed = []
        for case in cases:
            result = subprocess.run([str(exe), case], timeout=5, check=False)
            if result.returncode:
                failed.append(case)
        if failed:
            raise SystemExit("FAIL: " + ", ".join(failed))
    print(f"PASS: {len(cases)} actual serial-core/GENI/PM lifecycle cases")
    print("SOURCE: GENI SHA256=" + hashlib.sha256(geni.encode()).hexdigest())
    print("SOURCE: runtime SHA256=" + hashlib.sha256(runtime.encode()).hexdigest())
    print("SOURCE: serial_core SHA256=" + hashlib.sha256(core.encode()).hexdigest())


if __name__ == "__main__":
    main()
