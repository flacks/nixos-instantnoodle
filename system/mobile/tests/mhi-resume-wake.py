"""Exercise the real MHI resume function with a modem requiring a wake hold."""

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
    source = (root / "drivers/bus/mhi/host/pm.c").read_text()
    resume = function(source, "__mhi_pm_resume")
    harness = Path(__file__).with_suffix(".c").read_text().replace("/* REAL RESUME */", resume)
    harness = harness.replace(
        "/* TRACE CAPABILITY */",
        "#define HAVE_RESUME_TRACE " + str(int("mhi_resume_snapshot_locked" in resume)),
    )
    cases = (
        "modem-m0", "modem-m2", "modem-timeout", "modem-error", "modem-force",
        "disabled", "initial-error", "non-m3", "invalid-transition",
        "generic-m0", "generic-m2", "generic-timeout", "generic-error", "repeat",
        "modem-trace-m0", "modem-trace-timeout", "generic-trace-m0", "inaccessible", "inaccessible-force",
    )
    with tempfile.TemporaryDirectory(
        prefix="oneplus8-mhi-wake-", dir=os.environ.get("NIX_BUILD_TOP", "/tmp")
    ) as work:
        c, exe = Path(work) / "test.c", Path(work) / "test"
        c.write_text(harness)
        subprocess.run(
            [os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
             str(c), "-o", str(exe)], check=True,
        )
        failed = []
        for case in cases:
            result = subprocess.run([str(exe), case], timeout=5, check=False)
            if result.returncode:
                failed.append(case)
        if failed:
            raise SystemExit("FAIL: " + ", ".join(failed))
    print(f"PASS: {len(cases)} real MHI resume wake-ownership cases")
    print("SOURCE: pm.c SHA256=" + hashlib.sha256(source.encode()).hexdigest())


if __name__ == "__main__":
    main()
