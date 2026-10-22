"""Exercise actual LPASS macro PM callbacks with counted clocks and failures."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"^(?:static )?(?:inline )?(?:int|void|bool)[^\n;{}=]*\b" + name + r"\(", source, re.M)
    if match is None:
        return ""
    return source[match.start() : source.index("\n}", match.end()) + 2]


def main():
    root = Path(sys.argv[1])
    harness = Path(__file__).with_suffix(".c").read_text()
    failures = []
    for kind in ("rx", "tx", "va"):
        source = (root / f"sound/soc/codecs/lpass-{kind}-macro.c").read_text()
        names = (
            f"{kind}_macro_disable_clocks",
            f"{kind}_macro_enable_clocks",
            f"{kind}_macro_runtime_suspend",
            f"{kind}_macro_runtime_resume",
            f"{kind}_macro_pm_disable",
        )
        callbacks = "\n\n".join(function(source, name) for name in names)
        assert function(source, names[2]) and function(source, names[3])
        if not function(source, names[-1]):
            # The proposed upstream conversion only registers this core action.
            core = (root / "drivers/base/power/runtime.c").read_text()
            callbacks += "\n" + function(core, "pm_runtime_disable_action").replace(
                "pm_runtime_disable_action", f"{kind}_macro_pm_disable"
            )
        callbacks = callbacks.replace(f"{kind}_macro", "macro")
        with tempfile.TemporaryDirectory(prefix=f"lpass-{kind}-clocks-") as work:
            c, exe = Path(work) / "test.c", Path(work) / "test"
            c.write_text(harness.replace("/* DRIVER FUNCTIONS */", callbacks))
            subprocess.run(
                [os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                 "-Werror", "-Wno-unused-function", str(c), "-o", str(exe)],
                check=True,
            )
            for case in ("idle", "cycles", "shared", "clock-errors", "cache-error",
                         "remove-active", "remove-idle"):
                result = subprocess.run([str(exe), kind, case], timeout=5)
                if result.returncode:
                    failures.append(f"{kind}/{case}")
    if failures:
        raise SystemExit("FAIL: " + ", ".join(failures))
    print("PASS: RX/TX/VA idle votes, 100 cycles, shared owners and failure unwind")


if __name__ == "__main__":
    main()
