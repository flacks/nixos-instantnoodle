"""Build public, synthetic stage-1 fixtures; never retain the signing key."""
import os
import json
from pathlib import Path
import random
import shutil
import subprocess
import sys

out = Path(sys.argv[1])
out.mkdir()
os.umask(0o077)


def run(*args):
    subprocess.run([str(x) for x in args], check=True)


gen = "/nix/store/" + "0" * 32 + "-stage2-a/init"
source = Path("source")
init = source / gen.lstrip("/")
init.parent.mkdir(parents=True)
init.write_text("fixture generation A\n")
init.chmod(0o644)
(source / "padding").write_bytes(random.Random(0).randbytes(128 * 1024))
run("openssl", "genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:4096", "-out", "owner.pem")
try:
    run("avbtool", "extract_public_key", "--key", "owner.pem", "--output", out / "owner.avbpubkey")
    run("mksquashfs", source, out / "stage2_a.img", "-noappend", "-all-root", "-no-xattrs",
        "-processors", "1", "-mem", "32M", "-comp", "gzip", "-no-progress")
    run("avbtool", "add_hashtree_footer", "--image", out / "stage2_a.img", "--partition_name", "stage2",
        "--partition_size", str(4 * 1024 * 1024), "--hash_algorithm", "sha256", "--salt", "62" * 32,
        "--do_not_generate_fec", "--output_vbmeta_image", "stage2.vbmeta", "--do_not_append_vbmeta_image")
    for name in ("kernel", "ramdisk", "dtb"):
        Path(name).write_bytes(("Synthetic " + name + "\n").encode() * 512)
    run("mkbootimg", "--header_version", "2", "--pagesize", "4096", "--kernel", "kernel",
        "--ramdisk", "ramdisk", "--dtb", "dtb", "--cmdline", "mobile.test=fixture", "--output", out / "boot_a.img")
    run("avbtool", "add_hash_footer", "--image", out / "boot_a.img", "--partition_name", "boot",
        "--partition_size", str(4 * 1024 * 1024), "--hash_algorithm", "sha256", "--salt", "62" * 32,
        "--output_vbmeta_image", "boot.vbmeta")
    for name, generation in (("vbmeta_a.img", gen), ("missing.img", gen.replace("stage2-a", "absent"))):
        run("avbtool", "make_vbmeta_image", "--output", out / name, "--algorithm", "SHA256_RSA4096",
            "--key", "owner.pem", "--rollback_index", "42", "--prop", "mobile.nixos.generation:" + generation,
            "--include_descriptors_from_image", "boot.vbmeta", "--include_descriptors_from_image", "stage2.vbmeta")
    if "execSpec" in os.environ:
        spec = json.loads(os.environ["execSpec"])
        tree = Path("exec-source")
        for path in Path(spec["closure"]).read_text().splitlines():
            destination = tree / path.lstrip("/")
            destination.parent.mkdir(parents=True, exist_ok=True)
            if Path(path).is_dir():
                shutil.copytree(path, destination, symlinks=True)
            else:
                shutil.copyfile(path, destination, follow_symlinks=False)
        for name in ("proc", "sys", "dev", "run"):
            (tree / name).mkdir()
        generations = {}
        for name in ("good", "symlink", "interpreter", "library", "missing"):
            generation = "/nix/store/" + "0" * 32 + "-exec-" + name + "/init"
            generations[name] = generation
            if name == "missing":
                continue
            entry = tree / generation.lstrip("/")
            entry.parent.mkdir(parents=True)
            if name == "symlink":
                entry.symlink_to(generations["good"])
                continue
            interpreter = "/old-root-interpreter" if name == "interpreter" else spec["shell"]
            program = spec["proof"]
            if name == "library":
                broken = entry.parent / "broken-proof"
                shutil.copyfile(program, broken)
                broken.chmod(0o755)
                run("patchelf", "--replace-needed", "libc.so.6", "libc-fixture-absent.so", broken)
                program = "/" + str(broken.relative_to(tree))
            entry.write_text(f'#!{interpreter}\nexport FIXTURE_SHELL=dash\nexec {program} proof "$0"\n')
            entry.chmod(0o755)
        (tree / "padding").write_bytes(random.Random(1).randbytes(128 * 1024))
        run("mksquashfs", tree, out / "exec-stage2.img", "-noappend", "-all-root", "-no-xattrs",
            "-processors", "1", "-mem", "32M", "-comp", "gzip", "-no-progress")
        run("avbtool", "add_hashtree_footer", "--image", out / "exec-stage2.img", "--partition_name", "stage2",
            "--partition_size", str(32 * 1024 * 1024), "--hash_algorithm", "sha256", "--salt", "63" * 32,
            "--do_not_generate_fec", "--output_vbmeta_image", "exec-stage2.vbmeta", "--do_not_append_vbmeta_image")
        for name, generation in generations.items():
            run("avbtool", "make_vbmeta_image", "--output", out / ("exec-" + name + ".img"),
                "--algorithm", "SHA256_RSA4096", "--key", "owner.pem", "--rollback_index", "42",
                "--prop", "mobile.nixos.generation:" + generation,
                "--include_descriptors_from_image", "boot.vbmeta", "--include_descriptors_from_image", "exec-stage2.vbmeta")
finally:
    Path("owner.pem").unlink(missing_ok=True)
expected = {"boot_a.img", "missing.img", "owner.avbpubkey", "stage2_a.img", "vbmeta_a.img"}
if "execSpec" in os.environ:
    expected.update({"exec-stage2.img"} | {"exec-" + name + ".img" for name in generations})
assert {p.name for p in out.iterdir()} == expected
