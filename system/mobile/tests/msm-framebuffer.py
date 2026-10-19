#!/usr/bin/env python3
"""Exercise actual MSM pin callbacks under controlled overlap and pin failure.

Pass an unpacked kernel source tree, optionally with a candidate already applied.
Only kernel plumbing is stubbed; the struct and callback bodies come from that
tree. No device, display pixels or kernel module are involved.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    start = source.index("\n", source.index(name + "(")) + 1
    while source[start] != "{":
        start = source.index("\n", start) + 1
    signature = source.rfind("\n", 0, source.index(name + "(")) + 1
    end = source.index("\n}", start) + 2
    return source[signature:end]


def main():
    root = Path(sys.argv[1])
    source = (root / "drivers/gpu/drm/msm/msm_fb.c").read_text()
    start = source.index("struct msm_framebuffer {")
    structure = source[start : source.index("\n};", start) + 3]
    callbacks = "\n\n".join(
        function(source, name)
        for name in ("msm_framebuffer_prepare", "msm_framebuffer_cleanup")
    )
    harness = Path(__file__).with_suffix(".c").read_text()
    harness = harness.replace("/* FRAMEBUFFER STRUCT */", structure)
    harness = harness.replace("/* FRAMEBUFFER CALLBACKS */", callbacks)
    dpu = root / "drivers/gpu/drm/msm/disp/dpu1"
    physical = (dpu / "dpu_encoder_phys_wb.c").read_text()
    operation = "int" if "static int dpu_encoder_phys_wb_prepare_wb_job(" in physical else "void"
    writeback = Path(__file__).with_name("msm-writeback.c").read_text()
    writeback = writeback.replace("/* PREPARE RETURN TYPE */", operation)
    for marker, text, names in (
        ("PHYSICAL", physical,
         ("dpu_encoder_phys_wb_prepare_wb_job", "dpu_encoder_phys_wb_cleanup_wb_job")),
        ("ENCODER", (dpu / "dpu_encoder.c").read_text(),
         ("dpu_encoder_prepare_wb_job", "dpu_encoder_cleanup_wb_job")),
        ("CONNECTOR", (dpu / "dpu_writeback.c").read_text(),
         ("dpu_wb_conn_prepare_job", "dpu_wb_conn_cleanup_job")),
        ("DRM", (root / "drivers/gpu/drm/drm_writeback.c").read_text(),
         ("drm_writeback_prepare_job",)),
    ):
        writeback = writeback.replace(
            "/* " + marker + " CALLBACKS */",
            "\n\n".join(function(text, name) for name in names),
        )
    harness = harness.replace("/* WRITEBACK TEST */", writeback)
    # The baseline has no lock. Initialization is outside the callbacks under
    # test; the full kernel build validates the real initializer separately.
    harness = harness.replace(
        "/* INITIALIZE LOCK */",
        "mutex_init(&fb.lock);" if "struct mutex lock;" in structure else "",
    )
    scratch = os.environ.get("NIX_BUILD_TOP", "/dev/shm")
    with tempfile.TemporaryDirectory(prefix="oneplus8-msm-fb-", dir=scratch) as tmp:
        c = Path(tmp) / "test.c"
        exe = Path(tmp) / "test"
        c.write_text(harness)
        subprocess.run(
            [os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra",
             "-Werror", "-Wno-unused-function", "-pthread", str(c), "-o", str(exe)],
            check=True,
        )
        failed = []
        for case in ("cleanup-overlap", "prepare-overlap", "pin-failure", "writeback"):
            result = subprocess.run([str(exe), case], timeout=10)
            if result.returncode:
                failed.append(case)
        if failed:
            raise SystemExit("FAIL: " + ", ".join(failed))
    print("PASS: real MSM callbacks serialize both overlaps and unwind each plane failure")


if __name__ == "__main__":
    main()
