"""Exercise actual QRTR PM callbacks with changing hardware state and failures."""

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
    source = (Path(sys.argv[1]) / "net/qrtr/mhi.c").read_text()
    start = source.index("struct qrtr_mhi_dev {")
    context = source[start : source.index("\n};", start) + 3]
    callbacks = "\n\n".join(
        function(source, name)
        for name in (
            "qcom_mhi_qrtr_pm_suspend_late",
            "qcom_mhi_qrtr_pm_resume_early",
        )
    )
    harness = Path(__file__).with_suffix(".c").read_text()
    harness = harness.replace("/* REAL DEVICE CONTEXT */", context)
    harness = harness.replace("/* REAL PM CALLBACKS */", callbacks)
    cases = (
        "retained-m3",
        "retained-m0",
        "retained-inaccessible",
        "stopped-m0",
        "stopped-m3",
        "prepare-failure-retry",
        "queue-failure-retry",
        "repeated-cycles",
        "separate-devices",
    )
    with tempfile.TemporaryDirectory(
        prefix="oneplus8-qrtr-resume-", dir=os.environ.get("NIX_BUILD_TOP", "/tmp")
    ) as work:
        c, exe = Path(work) / "test.c", Path(work) / "test"
        c.write_text(harness)
        subprocess.run(
            [
                os.environ.get("CC", "cc"),
                "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                str(c), "-o", str(exe),
            ],
            check=True,
        )
        failed = []
        for case in cases:
            result = subprocess.run([str(exe), case], timeout=5, check=False)
            if result.returncode:
                failed.append(case)
        if failed:
            raise SystemExit("FAIL: " + ", ".join(failed))
    print(f"PASS: {len(cases)} real QRTR suspend/resume lifecycle cases")


if __name__ == "__main__":
    main()
