"""Run the real PCI recovery callbacks against a deferred firmware loader."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path


def function(source, name):
    signature = source.index(name + "(")
    start = source.rfind("\n", 0, signature) + 1
    end = source.index("\n}", signature) + 2
    return source[start:end]


def main():
    root = Path(sys.argv[1])
    source = (root / "drivers/bus/mhi/host/pci_generic.c").read_text()
    names = ("mhi_pci_recovery_work", "mhi_pci_reset_done")
    callbacks = "\n\n".join(function(source, name) for name in names)
    harness = Path(__file__).with_suffix(".c").read_text()
    harness = harness.replace("/* RECOVERY CALLBACKS */", callbacks)
    with tempfile.TemporaryDirectory(
        prefix="oneplus8-mhi-recovery-", dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm")
    ) as work:
        c = Path(work) / "test.c"
        exe = Path(work) / "test"
        c.write_text(harness)
        subprocess.run(
            [
                os.environ.get("CC", "cc"),
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-function",
                str(c),
                "-o",
                str(exe),
            ],
            check=True,
        )
        failed = []
        for callback in ("reset", "recovery"):
            for case in (
                "embedded",
                "generic",
                "prepare-failure",
                "start-failure",
                "offline",
            ):
                result = subprocess.run(
                    [str(exe), callback, case], timeout=5, check=False
                )
                if result.returncode:
                    failed.append(callback + "/" + case)
        if failed:
            raise SystemExit("FAIL: " + ", ".join(failed))
    print("PASS: 10 real PCI callback cases, including deferred firmware loading")


if __name__ == "__main__":
    main()
