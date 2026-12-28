"""Compile the observer against deterministic kernel API doubles."""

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
    subprocess.run(
        [
            *cc,
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-UNDEBUG",
            "-I" + directory,
            str(src / "test.c"),
            "-o",
            str(tmp / "test"),
        ],
        check=True,
    )
    subprocess.run([str(tmp / "test")], check=True)
