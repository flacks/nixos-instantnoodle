"""Exercise GENI suspend with actual serial-core ordering and a pending IRQ."""

import hashlib
import os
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
        ("REAL GENI SUSPEND", geni, "qcom_geni_serial_suspend"),
        ("REAL GENI SHUTDOWN", geni, "qcom_geni_serial_shutdown"),
        ("REAL GENI STARTUP", geni, "qcom_geni_serial_startup"),
    ):
        harness = harness.replace("/* " + marker + " */", function(source, name))
    cases = ("pending-tx", "pending-rx", "pending-drain", "repeat",
             "wakeup", "uninitialized", "console", "console-kept-awake",
             "already-masked", "initial-setup")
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
    print(f"PASS: {len(cases)} actual serial-core/GENI suspend IRQ cases")
    print("SOURCE: GENI SHA256=" + hashlib.sha256(geni.encode()).hexdigest())
    print("SOURCE: serial_core SHA256=" + hashlib.sha256(core.encode()).hexdigest())


if __name__ == "__main__":
    main()
