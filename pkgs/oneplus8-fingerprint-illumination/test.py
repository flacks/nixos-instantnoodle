"""Apply the real patch and execute its panel state transitions with DSI doubles."""

from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

here = Path(__file__).parent
panel = "drivers/gpu/drm/panel/panel-samsung-amb655uv01.c"
base_patch = Path(sys.argv[1]).read_text().split(f"diff --git a/{panel} b/{panel}")[1]
base = (
    "\n".join(
        line[1:]
        for line in base_patch.splitlines()
        if line.startswith("+") and not line.startswith("+++")
    )
    + "\n"
)
with tempfile.TemporaryDirectory(
    dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm"), prefix="fp-illumination-"
) as temp:
    root = Path(temp)
    source_path = root / panel
    source_path.parent.mkdir(parents=True)
    source_path.write_text(base)
    subprocess.run(
        ["patch", "-p1", "--fuzz=0", "-i", str(here / "panel-hbm.patch")],
        cwd=root,
        check=True,
    )
    source = source_path.read_text()
    names = [
        "set_brightness_locked",
        "hbm_stop_locked",
        "hbm_timeout",
        "hbm_get",
        "hbm_set",
        "unprepare",
        "bl_update_status",
        "bl_get_brightness",
        "hbm_cleanup",
    ]
    parts = [re.search(r"struct samsung_amb655uv01 \{.*?\n\};", source, re.S)[0]]
    for name in names:
        parts.append(
            re.search(
                r"static (?:int|void) samsung_amb655uv01_" + name + r"\(.*?\n\}",
                source,
                re.S,
            )[0]
        )
    code = root / "test.c"
    code.write_text(
        (here / "test.c").read_text().replace("/* PANEL_SOURCE */", "\n".join(parts))
    )
    binary = root / "test"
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
            str(code),
            "-o",
            str(binary),
        ],
        env=dict(os.environ, TMPDIR=temp),
        check=True,
    )
    subprocess.run([str(binary)], check=True)
