"""Compile and exercise the actual TEE frontend with fake firmware and SCM."""

import argparse
import hashlib
import os
import re
import resource
import subprocess
import tarfile
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--firmware-archive", type=Path)
parser.add_argument("--expected-packed-sha256")
args = parser.parse_args()
if args.firmware_archive and not args.expected_packed_sha256:
    parser.error("--firmware-archive requires --expected-packed-sha256")
here = Path(__file__).parent
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def source(p):
    return "\n".join(
        line for line in p.read_text().splitlines() if not line.startswith("#include")
    )


harness = (here / "test-harness.c").read_text()
header = source(here.parent / "qseecom-app-lifecycle/lifecycle.h")
# The kernel header declares exported functions; host doubles have local linkage.
header = header.replace("\nint qcom_", "\nstatic int qcom_")
harness = harness.replace("/* LIFECYCLE_HEADER */", header)
harness = harness.replace("/* IMAGE_SOURCE */", source(here / "image.c"))
harness = harness.replace("/* CORE_SOURCE */", source(here / "core.c"))
with tempfile.TemporaryDirectory(
    dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm"), prefix="qsee-tee-test-"
) as d:
    code, binary = Path(d) / "test.c", Path(d) / "test"
    code.write_text(harness)
    command = [
        os.environ.get("CC", "cc"),
        "-std=gnu11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wno-unused-parameter",
        "-Wno-unused-function",
        "-fsanitize=undefined",
        "-fno-sanitize-recover=all",
        str(code),
        "-o",
        str(binary),
    ]
    env = dict(os.environ, TMPDIR=d)
    subprocess.run(command, env=env, check=True)
    subprocess.run([str(binary)], check=True)
    if args.firmware_archive:
        fixtures = Path(d) / "firmware"
        fixtures.mkdir()
        seen = set()
        with tarfile.open(args.firmware_archive) as archive:
            for item in archive:
                name = Path(item.name).name
                if not re.fullmatch(r"gfp9608\.(mdt|b[0-9]{2})", name):
                    continue
                assert (
                    item.isfile() and name not in seen and item.size <= 16 * 1024 * 1024
                )
                seen.add(name)
                (fixtures / name).write_bytes(archive.extractfile(item).read())
        packed = Path(d) / "packed"
        subprocess.run([str(binary), str(fixtures), str(packed)], check=True)
        digest = hashlib.sha256(packed.read_bytes()).hexdigest()
        assert digest == args.expected_packed_sha256, digest
        print("Exact installed firmware assembly matches the previously loaded image")

    mutations = {
        "skip startup staging reserve": (
            "if (load_buffer_size) {",
            "if (false) {",
        ),
        "reuse unresolved startup staging": (
            "if (completion != QCOM_QSEECOM_UNRESOLVED) {",
            "if (true) {",
        ),
        "retain firmware in reusable staging": (
            "memzero_explicit(b->data, b->size);\n\t\t\treturn;",
            "/* no clearing */\n\t\t\treturn;",
        ),
        "lose request response alias": (
            "off[1] = off[0];",
            "off[1] = total; total += PAGE_ALIGN(size[1]);",
        ),
        "free unresolved staging": (
            "if (completion == QCOM_QSEECOM_UNRESOLVED) {",
            "if (false) {",
        ),
        "reuse timed out mapped buffer": (
            "l->disabled = true;\n\t\tl->owner->supp_broken = true;",
            "l->disabled = false;\n\t\tl->owner->supp_broken = false;",
        ),
        "ignore error pointer": ("if (IS_ERR(shm))", "if (!shm)"),
        "lose input SHM reference": (
            "tee_shm_put(p[i].u.memref.shm);",
            "(void)p[i].u.memref.shm;",
        ),
        "release failed shutdown": (
            "if (ret) {\n\t\t\tqsee_retain(q);\n\t\t\treturn;\n\t\t}",
            "if (ret && false) {\n\t\t\tqsee_retain(q);\n\t\t\treturn;\n\t\t}",
        ),
        "shut down resident app": ("if (app->owned) {", "if (true) {"),
        "ignore resident permission": ("if (!allow_keymaster)", "if (false)"),
        "accept stale cookie": ("p[0].u.value.a != q->cookie)", "false)"),
    }
    for label, (old, new) in mutations.items():
        assert harness.count(old) == 1, label
        code.write_text(harness.replace(old, new))
        subprocess.run(command, env=env, check=True)
        result = subprocess.run(
            [str(binary)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        assert result.returncode != 0, label
        print(f"Rejected mutation: {label}")
