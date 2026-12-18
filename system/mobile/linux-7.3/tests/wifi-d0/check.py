"""Exercise the real D0 callbacks in the Linux PCI suspend sequence."""

import os, re, subprocess, sys, tempfile
from pathlib import Path

assert __debug__
pci, bus = (Path(name).read_text() for name in sys.argv[1:])


def fn(s, name):
    m = re.search(
        r"(?m)^static (?:__maybe_unused )?(?:int|void) " + name + r"\([^;]*?\)\n\{", s
    )
    assert m, name
    return s[m.start() : s.index("\n}", m.end()) + 2]


fixture = Path(__file__).with_suffix(".c").read_text()
callbacks = [
    fn(pci, f) for f in ["ath11k_pci_wifi_keep_d0", "ath11k_pci_pm_suspend_noirq"]
]
callbacks += [
    fn(bus, f)
    for f in ["pci_pm_suspend_noirq", "pci_pm_default_resume", "pci_pm_resume"]
]
with tempfile.TemporaryDirectory() as tmp:
    p = Path(tmp) / "check"
    code = fixture.replace("/* CALLBACKS */", "\n".join(callbacks))
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=undefined",
            "-fno-sanitize-recover=all",
            "-x",
            "c",
            "-",
            "-o",
            p,
        ],
        input=code,
        text=True,
        check=True,
    )
    subprocess.run([p], check=True, timeout=5)
