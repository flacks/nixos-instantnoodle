"""Check actual PCI removal ordering and the embedded-only power transition."""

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
    source = (root / "drivers/bus/mhi/host/pci_generic.c").read_text()
    names = ("mhi_pci_remove",)
    try:
        callbacks = "\n\n".join(function(source, name) for name in names)
    except ValueError as error:
        raise SystemExit("FAIL: no PCI removal callback") from error
    harness = Path(__file__).with_suffix(".c").read_text()
    harness = harness.replace("/* DRIVER FUNCTIONS */", callbacks)
    with tempfile.TemporaryDirectory(
        prefix="mhi-shutdown-", dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm")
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
    print(
        "PASS: actual PCI remove profile isolation, DMA teardown ordering and power-state failures"
    )


if __name__ == "__main__":
    main()
