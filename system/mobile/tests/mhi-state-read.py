"""Check real MHI state decoding, with only the MMIO reader substituted."""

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
    source = (root / "drivers/bus/mhi/host/main.c").read_text()
    callbacks = "\n\n".join(
        function(source, name)
        for name in ("mhi_read_reg", "mhi_read_reg_field", "mhi_get_mhi_state")
    )
    harness = Path(__file__).with_suffix(".c").read_text()
    harness = harness.replace("/* REAL READERS */", callbacks)
    with tempfile.TemporaryDirectory(
        prefix="oneplus8-mhi-state-", dir=os.environ.get("NIX_BUILD_TOP", "/tmp")
    ) as work:
        c, exe = Path(work) / "test.c", Path(work) / "test"
        c.write_text(harness)
        subprocess.run(
            [os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
             "-Werror", str(c), "-o", str(exe)], check=True,
        )
        failed = []
        for case in (
            "reset", "ready", "m0", "m3", "sys-err", "sys-err-status",
            "inaccessible", "read-error", "other-register",
        ):
            if subprocess.run([str(exe), case], timeout=5).returncode:
                failed.append(case)
        if failed:
            raise SystemExit("FAIL: " + ", ".join(failed))
    print("PASS: 9 real MHI register/state decoding cases")


if __name__ == "__main__":
    main()
