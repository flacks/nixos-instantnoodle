"""Exercise the actual IRQ handler and power sequence across board sessions."""

import os
import subprocess
import tempfile
from pathlib import Path

here = Path(__file__).parent
source = Path(
    os.environ.get(
        "FP_BOARD_SOURCE", here.parent / "oneplus8-fingerprint-lifecycle/board.h"
    )
).read_text()


def function(name):
    start = source.index(
        "static ", source.rfind("\n}", 0, source.index(name + "(")) + 2
    )
    end = source.index("\n}", source.index(name + "(", start)) + 2
    return source[start:end]


code = (
    (here / "test-board.c")
    .read_text()
    .replace(
        "/* BOARD_SOURCE */",
        "\n\n".join(function(name) for name in ("fingerprint_irq", "power_on")),
    )
)
with tempfile.TemporaryDirectory(
    dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm"), prefix="fp-board-"
) as directory:
    path = Path(directory)
    (path / "test.c").write_text(code)
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-fsanitize=undefined",
            "-fno-sanitize-recover=all",
            str(path / "test.c"),
            "-o",
            str(path / "test"),
        ],
        env=dict(os.environ, TMPDIR=directory),
        check=True,
    )
    subprocess.run([str(path / "test")], check=True)
