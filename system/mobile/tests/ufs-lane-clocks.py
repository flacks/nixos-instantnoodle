"""Run the production Qualcomm UFS clock helpers against counted clock handles."""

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
    source = (Path(sys.argv[1]) / "drivers/ufs/host/ufs-qcom.c").read_text()
    names = (
        "ufs_qcom_disable_lane_clks",
        "ufs_qcom_enable_lane_clks",
        "ufs_qcom_init_lane_clks",
    )
    callbacks = "\n\n".join(function(source, name) for name in names)
    harness = Path(__file__).with_suffix(".c").read_text()
    with tempfile.TemporaryDirectory(prefix="ufs-lane-clocks-") as work:
        c = Path(work) / "test.c"
        exe = Path(work) / "test"
        c.write_text(harness.replace("/* DRIVER FUNCTIONS */", callbacks))
        subprocess.run(
            [os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
             "-Werror", "-Wno-unused-function", str(c), "-o", str(exe)],
            check=True,
        )
        failures = []
        for case in ("ownership", "repeat", "single-lane", "acpi", "enable-errors", "lookup-errors"):
            result = subprocess.run([str(exe), case], timeout=5)
            if result.returncode:
                failures.append(case)
        if failures:
            raise SystemExit("FAIL: " + ", ".join(failures))
    print("PASS: real UFS lane clock ownership, repeated resume, one-lane/ACPI and failure unwind")


if __name__ == "__main__":
    main()
