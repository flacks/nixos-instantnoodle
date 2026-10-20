"""Exercise the real PCI resume callback with lost MSI and deferred polling."""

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
    callbacks = "\n\n".join(
        function(source, name)
        for name in (
            "mhi_pci_poll_stop",
            "mhi_pci_poll_start",
            "mhi_pci_runtime_resume",
        )
    )
    harness = Path(__file__).with_suffix(".c").read_text()
    harness = harness.replace("/* RESUME CALLBACKS */", callbacks)
    with tempfile.TemporaryDirectory(
        prefix="oneplus8-mhi-resume-", dir=os.environ.get("NIX_BUILD_TOP", "/tmp")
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
        for case in (
            "lost-msi",
            "generic",
            "resume-failure",
            "enable-failure",
            "inaccessible-link",
            "inaccessible-bootstrap",
            "inaccessible-not-started",
            "not-started",
            "bootstrap",
            "already-resumed",
            "virtual-function",
        ):
            result = subprocess.run([str(exe), case], timeout=5, check=False)
            if result.returncode:
                failed.append(case)
        if failed:
            raise SystemExit("FAIL: " + ", ".join(failed))
    print("PASS: 11 real PCI resume cases, including lost MSI and fenced recovery")


if __name__ == "__main__":
    main()
