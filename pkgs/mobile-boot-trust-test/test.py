"""Disposable AVB -> verity -> generation-selection acceptance matrix.

Uses real upstream libavb, avbtool, veritysetup and SquashFS tools. The boot
payload is synthetic and not bootable. Keys/images live only in RAM. Default mode performs userspace verification. Optional kernel mode mounts
only disposable verified SquashFS fixtures in a private mount namespace. No
fixture is executed or enrolled. This is not a production stage-1 implementation.
"""
from pathlib import Path
import json
import os
import random
import struct
import subprocess
import sys
import tempfile

verifier = str(Path(sys.argv[1]).resolve())
report_path = None if sys.argv[2] == "-" else Path(sys.argv[2]).resolve()
kernel_mode = len(sys.argv) == 5 and sys.argv[3] == "--kernel"
assert len(sys.argv) == 3 or kernel_mode
if kernel_mode:
    from kernel import consume, preflight
    preflight()
    reader = str(Path(sys.argv[4]).resolve())
GEN_A = "/nix/store/" + "0" * 32 + "-stage2-a/init"
GEN_B = "/nix/store/" + "1" * 32 + "-stage2-b/init"
SALT = "62" * 32
results = []


def run(*args, check=True):
    p = subprocess.run([str(a) for a in args], capture_output=True, timeout=40)
    if check and p.returncode:
        raise AssertionError((args[0], p.returncode, p.stderr.decode(errors="replace")))
    return p


def flip(path, offset):
    data = bytearray(path.read_bytes())
    assert 0 <= offset < len(data)
    data[offset] ^= 1
    path.write_bytes(data)


with tempfile.TemporaryDirectory(prefix="mobile-boot-trust-", dir="/run" if kernel_mode else "/dev/shm") as tmp:
    root = Path(tmp)
    os.chmod(root, 0o700)
    previous = Path.cwd()
    os.chdir(root)
    try:
        for name in ("owner", "wrong"):
            run("openssl", "genpkey", "-algorithm", "RSA", "-pkeyopt",
                "rsa_keygen_bits:4096", "-out", name + ".pem")
            os.chmod(name + ".pem", 0o600)
            run("avbtool", "extract_public_key", "--key", name + ".pem",
                "--output", name + ".avbpubkey")
            assert Path(name + ".avbpubkey").stat().st_size == 1032

        source = root / "source"
        for generation, marker in ((GEN_A, b"fixture generation A\n"),
                                   (GEN_B, b"fixture generation B\n")):
            init = source / generation.lstrip("/")
            init.parent.mkdir(parents=True, exist_ok=True)
            init.write_bytes(marker)  # Deliberately not executable.
        (source / "padding").write_bytes(random.Random(0).randbytes(128 * 1024))

        def pack():
            Path("stage2_a.img").unlink(missing_ok=True)
            run("mksquashfs", source, "stage2_a.img", "-noappend", "-all-root",
                "-no-xattrs", "-processors", "1", "-mem", "32M", "-comp", "gzip", "-no-progress")
            run("avbtool", "add_hashtree_footer", "--image", "stage2_a.img",
                "--partition_name", "stage2", "--partition_size", str(4 * 1024 * 1024),
                "--hash_algorithm", "sha256", "--salt", SALT, "--do_not_generate_fec",
                "--output_vbmeta_image", "stage2.vbmeta", "--do_not_append_vbmeta_image")

        pack()

        for name in ("kernel", "ramdisk", "dtb"):
            Path(name).write_bytes(("Synthetic " + name + "\n").encode() * 512)
        run("mkbootimg", "--header_version", "2", "--pagesize", "4096",
            "--kernel", "kernel", "--ramdisk", "ramdisk", "--dtb", "dtb",
            "--cmdline", "console=tty1 mobile.test=fixture", "--output", "boot_a.img")
        run("avbtool", "add_hash_footer", "--image", "boot_a.img",
            "--partition_name", "boot", "--partition_size", str(4 * 1024 * 1024),
            "--hash_algorithm", "sha256", "--salt", SALT,
            "--output_vbmeta_image", "boot.vbmeta")

        def sign(*, generation=GEN_A, key="owner.pem", index=42, flags=0,
                 algorithm="SHA256_RSA4096", boot=True, stage2=True, extra=()):
            args = ["avbtool", "make_vbmeta_image", "--output", "vbmeta_a.img",
                    "--algorithm", algorithm, "--rollback_index", str(index),
                    "--flags", str(flags), "--prop", "mobile.nixos.generation:" + generation]
            if algorithm != "NONE":
                args += ["--key", key]
            for include, name in ((boot, "boot"), (stage2, "stage2")):
                if include:
                    args += ["--include_descriptors_from_image", name + ".vbmeta"]
            run(*args, *extra)

        sign()
        baseline = {name: Path(name).read_bytes() for name in
                    ("boot_a.img", "stage2_a.img", "vbmeta_a.img", "stage2.vbmeta")}
        required_avb = struct.unpack_from(">II", baseline["vbmeta_a.img"], 4)
        assert required_avb == (1, 0), "Keep the prototype within the AVB 1.0 format"

        def restore():
            for name, data in baseline.items():
                Path(name).write_bytes(data)

        def verify(*, floor=42, key="owner.avbpubkey", cross_mount=False, damage_after_verify=False):
            p = run(verifier, root, key, str(floor), check=False)
            assert p.returncode in (0, 1), (p.returncode, p.stderr.decode())
            data = json.loads(p.stdout)
            if p.returncode:
                assert set(data) == {"result"}, "Rejected metadata leaked a boot plan"
                return "avb", data
            assert data["result"] == "OK"
            if kernel_mode:
                if damage_after_verify:
                    flip(Path("stage2_a.img"), 8192)
                return consume(root, data, reader, cross_mount=cross_mount)
            assert not cross_mount and not damage_after_verify
            p = run("veritysetup", "verify", "stage2_a.img", "stage2_a.img",
                    data["root_hash"], "--no-superblock", "--format=1", "--hash=sha256",
                    "--data-block-size=4096", "--hash-block-size=4096",
                    "--data-blocks=" + str(data["data_bytes"] // 4096),
                    "--hash-offset=" + str(data["tree_offset"]), "--salt=" + data["salt"],
                    check=False)
            if p.returncode:
                return "verity", data
            p = run("unsquashfs", "-cat", "stage2_a.img",
                    data["generation"].lstrip("/"), check=False)
            if p.returncode:
                return "generation", data
            data["selected_marker"] = p.stdout.decode().strip()
            return "accepted", data

        def check(name, expected, *, avb_result=None, marker=None, **kwargs):
            phase, data = verify(**kwargs)
            assert phase == expected, (name, expected, phase, data)
            if avb_result is not None:
                assert data["result"] == avb_result, (name, data)
            if marker is not None:
                assert data["selected_marker"] == marker, (name, data)
            result = dict(test=name, passed=True, phase=phase, avb_result=data["result"])
            if kernel_mode:
                result["kernel"] = data.get("kernel", {"mapped": False, "mounted": False})
                if phase == "avb":
                    assert not run("losetup", "--associated", "stage2_a.img").stdout.strip()
            results.append(result)
            print("PASS:", name, "->", phase, flush=True,
                  file=sys.stderr if kernel_mode else sys.stdout)
            return data

        plan = check("trusted owner, intact boot/tree/filesystem", "accepted",
                     marker="fixture generation A")
        assert plan["rollback_index"] == 42
        check("wrong trust anchor", "avb", key="wrong.avbpubkey",
              avb_result="ERROR_PUBLIC_KEY_REJECTED")
        sign(key="wrong.pem")
        check("valid signature from untrusted signer", "avb",
              avb_result="ERROR_PUBLIC_KEY_REJECTED")
        sign(algorithm="NONE")
        check("unsigned vbmeta", "avb", avb_result="ERROR_VERIFICATION")
        restore()
        signature_offset = 256 + struct.unpack_from(">Q", baseline["vbmeta_a.img"], 48)[0]
        flip(Path("vbmeta_a.img"), signature_offset)
        check("corrupted vbmeta signature", "avb", avb_result="ERROR_VERIFICATION")

        header = baseline["boot_a.img"]
        assert header[:8] == b"ANDROID!" and struct.unpack_from("<I", header, 40)[0] == 2
        align = lambda n: (n + 4095) // 4096 * 4096
        ramdisk_offset = 4096 + align(struct.unpack_from("<I", header, 8)[0])
        dtb_offset = ramdisk_offset + align(struct.unpack_from("<I", header, 16)[0])
        for name, offset in (("kernel", 4096), ("ramdisk", ramdisk_offset),
                             ("DTB", dtb_offset), ("boot command line", 64)):
            restore()
            flip(Path("boot_a.img"), offset)
            check("altered " + name, "avb", avb_result="ERROR_VERIFICATION")

        restore()
        check("rollback below simulated protected floor", "avb", floor=43,
              avb_result="ERROR_ROLLBACK_INDEX")
        sign(index=43, generation=GEN_B)
        check("owner-signed update and generation B", "accepted", floor=43,
              marker="fixture generation B")
        for flag in (1, 2, 3):
            sign(flags=flag)
            check("signed verification-disable flags " + str(flag), "avb",
                  avb_result="POLICY_REJECTED")
        sign(boot=False)
        check("missing boot hash descriptor", "avb", avb_result="POLICY_REJECTED")
        sign(stage2=False)
        check("missing stage-2 hashtree descriptor", "avb", avb_result="POLICY_REJECTED")
        sign(extra=("--prop", "mobile.nixos.generation:" + GEN_B))
        check("ambiguous duplicate generation property", "avb", avb_result="POLICY_REJECTED")
        sign(generation="/nix/store/../../untrusted/init")
        check("signed generation path escapes store", "avb", avb_result="POLICY_REJECTED")

        restore()
        prop_offset = baseline["vbmeta_a.img"].index(GEN_A.encode())
        flip(Path("vbmeta_a.img"), prop_offset + 11)
        check("generation changed without signature", "avb", avb_result="ERROR_VERIFICATION")
        sign(generation="/nix/store/" + "2" * 32 + "-absent/init")
        check("signed generation missing from verified filesystem", "generation")

        for name, offset in (("stage-2 data", 8192), ("stage-2 hash tree", plan["tree_offset"])):
            restore()
            flip(Path("stage2_a.img"), offset)
            check("altered " + name + "; AVB metadata alone still valid", "verity")
        restore()
        with Path("stage2_a.img").open("r+b") as f:
            f.truncate(plan["tree_offset"])
        check("truncated stage-2 hash tree", "avb", avb_result="POLICY_REJECTED")

        restore()
        # Rebuild an internally consistent tree after altering data. Its new
        # root still cannot replace the root in the owner's signed metadata.
        with Path("stage2_a.img").open("r+b") as f:
            f.truncate(plan["data_bytes"])
        flip(Path("stage2_a.img"), 8192)
        run("avbtool", "add_hashtree_footer", "--image", "stage2_a.img",
            "--partition_name", "stage2", "--partition_size", str(4 * 1024 * 1024),
            "--hash_algorithm", "sha256", "--salt", SALT, "--do_not_generate_fec",
            "--output_vbmeta_image", "stage2.vbmeta", "--do_not_append_vbmeta_image")
        check("attacker rebuilt tree without owner signature", "verity")
        if kernel_mode:
            restore()
            check("data changed after AVB verification before mapper setup", "verity",
                  damage_after_verify=True)
            outside = root / "outside-marker"
            outside.write_bytes(b"UNVERIFIED OUTSIDE FIXTURE\n")
            linked_gen = "/nix/store/" + "3" * 32 + "-linked/init"
            link = source / linked_gen.lstrip("/")
            link.parent.mkdir(parents=True)
            for name, target, expected, marker in (
                ("absolute Nix symlink stays inside verified root", GEN_A, "accepted", "fixture generation A"),
                ("relative Nix symlink stays inside verified root", "../" + GEN_B.split("/")[-2] + "/init",
                 "accepted", "fixture generation B"),
                ("absolute symlink cannot read existing host file", str(outside), "generation", None),
                ("relative symlink cannot escape to host file", "../../../../outside-marker", "generation", None),
                ("symlink loop fails without fallback", "init", "generation", None),
            ):
                restore()
                link.unlink(missing_ok=True)
                link.symlink_to(target)
                pack()
                sign(generation=linked_gen)
                check(name, expected, marker=marker)
            restore()
            check("unverified bind mount over authenticated init rejected", "generation", cross_mount=True)
        restore()
        check("restored original fixture still accepted", "accepted",
              marker="fixture generation A")
    finally:
        os.chdir(previous)

assert not root.exists(), "RAM fixtures must be removed before publishing results"
report = dict(passed=True, tests=len(results), results=results,
              signing_algorithm="SHA256_RSA4096", public_key_bytes=1032,
              required_libavb=list(required_avb), android_boot_header=2,
              android_boot_page_size=4096, dm_verity_format=1,
              avbtool=run("avbtool", "version").stdout.decode().strip(),
              veritysetup=run("veritysetup", "--version").stdout.decode().strip(),
              scope="Synthetic boot/SquashFS fixtures; simulated lock and rollback state",
              kernel_enforced=kernel_mode, running_boot_authenticated=False, fixtures_removed=True,
              kernel_release=os.uname().release if kernel_mode else None,
              boot_id=Path("/proc/sys/kernel/random/boot_id").read_text().strip() if kernel_mode else None,
              limitations=["Not the exact proprietary ABL libavb build",
                           "No secure-storage rollback updates or device key-release test",
                           "No production stage-1 integration, actual boot authentication or protected rollback",
                           "Synthetic init markers were read, never executed"])
if report_path is None:
    print(json.dumps(report, indent=2))
else:
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(f"{len(results)} offline boot-trust checks passed; RAM fixtures removed.")
