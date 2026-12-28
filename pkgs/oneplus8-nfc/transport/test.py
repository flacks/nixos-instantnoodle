"""Exercise both entry points. The clock double checks timing and ownership."""

import os
import shlex
import subprocess
import tempfile
from pathlib import Path

src = Path(__file__).resolve().parent
headers = (
    "device",
    "err",
    "i2c",
    "module",
    "of",
    "of_platform",
    "platform_device",
    "string",
    "suspend",
)
with tempfile.TemporaryDirectory(prefix="nfc-observer-") as directory:
    tmp = Path(directory)
    (tmp / "linux").mkdir()
    for header in headers:
        (tmp / f"linux/{header}.h").touch()
    cc = shlex.split(os.environ.get("CC", "cc"))
    # Mirror Kbuild's two source directories with a fake BB3 provider.
    observe = tmp / "observe"
    observe.mkdir()
    for file in ("test.c", "reservation.h", "combined.c", "observe.c"):
        (observe / file).write_bytes((src / file).read_bytes())
    (tmp / "clock").mkdir()
    (tmp / "clock/bb3.h").touch()
    for flags in ([], ["-DTEST_COMBINED"]):
        subprocess.run(
            [
                *cc,
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-parameter",
                "-UNDEBUG",
                *flags,
                "-I" + directory,
                str(observe / "test.c"),
                "-o",
                str(tmp / "test"),
            ],
            check=True,
        )
        subprocess.run([str(tmp / "test")], check=True)
