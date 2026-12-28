"""Compile the L12A handoff with the supplied Linux regulator and runtime PM paths."""

import os
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

from test_transport import definition


def replay(kernel, tmp):
    here = Path(__file__).resolve().parent
    text = (kernel / "drivers/regulator/core.c").read_text()
    functions = (
        "_regulator_handle_consumer_enable",
        "_regulator_handle_consumer_disable",
        "_regulator_enable",
        "_regulator_disable",
    )
    (tmp / "regulator-core.inc").write_text(
        "\n".join(
            definition(text, f"static int {name}(struct regulator *regulator)\n{{")
            for name in functions
        )
    )
    pm = (kernel / "drivers/base/power/runtime.c").read_text()
    header = (kernel / "include/linux/pm_runtime.h").read_text()
    (tmp / "runtime.inc").write_text(
        definition(pm, "static int pm_runtime_get_conditional(")
        + definition(pm, "int pm_runtime_get_if_in_use(")
        + "".join(
            definition(header, f"static inline bool pm_runtime_{check}(")
            for check in ("suspended", "active", "enabled")
        )
    )
    test = tmp / "handoff"
    subprocess.run(
        [
            *shlex.split(os.environ.get("CC", "cc")),
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-UNDEBUG",
            "-I",
            str(tmp),
            str(here / "test_handoff.c"),
            "-o",
            str(test),
        ],
        check=True,
    )
    subprocess.run([str(test)], check=True, timeout=15)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="handoff-") as directory:
        replay(Path(sys.argv[1]), Path(directory))
