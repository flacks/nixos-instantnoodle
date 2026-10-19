"""Exercise real UFS pause callbacks with a query waiting for dispatch."""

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
    source = (Path(sys.argv[1]) / "drivers/ufs/core/ufshcd.c").read_text()
    names = (
        "ufshcd_dev_man_lock",
        "ufshcd_dev_man_unlock",
        "ufshcd_pause_command_processing",
        "ufshcd_resume_command_processing",
        "ufshcd_clock_scaling_prepare",
        "ufshcd_clock_scaling_unprepare",
    )
    callbacks = "\n\n".join(function(source, name) for name in names)
    harness = Path(__file__).with_suffix(".c").read_text()
    harness = harness.replace("/* DRIVER FUNCTIONS */", callbacks)
    with tempfile.TemporaryDirectory(
        prefix="ufs-clock-order-", dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm")
    ) as work:
        c = Path(work) / "test.c"
        exe = Path(work) / "test"
        c.write_text(harness)
        subprocess.run(
            [
                os.environ.get("CC", "cc"),
                "-std=gnu11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-parameter",
                str(c),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True, timeout=10)
    print("PASS: actual UFS query completion, clock/pause ordering and unwind")


if __name__ == "__main__":
    main()
