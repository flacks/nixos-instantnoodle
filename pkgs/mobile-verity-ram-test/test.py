"""Root-only dm-verity integration test. All fixture storage lives on /run tmpfs.

This deliberately does not authenticate a boot chain or unlock anything. Each
case gets fresh read-only loops and a fresh mapper to avoid warm-cache success.
Run in a private mount namespace so the test mount cannot propagate to services.
"""
import errno
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def run(*args, check=True):
    return subprocess.run(args, check=check, capture_output=True, text=True, timeout=30)


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def main():
    require(os.geteuid() == 0, "Run as root")
    if sys.argv[1:] != ["--private-mounts"]:
        require(not sys.argv[1:], "No arguments expected")
        os.execvp("unshare", ["unshare", "--mount", "--propagation", "private",
                             sys.executable, __file__, "--private-mounts"])
    require(run("findmnt", "-n", "-o", "FSTYPE", "-T", "/run").stdout.strip() == "tmpfs",
            "/run must be tmpfs")
    require(len(Path("/proc/swaps").read_text().splitlines()) == 1,
            "Disable swap before testing RAM-only fixtures")
    require("verity" in run("dmsetup", "targets").stdout, "Kernel lacks dm-verity")
    report = {"scope": "RAM-only kernel integrity; no boot authentication or disk unlock",
              "boot_id": Path("/proc/sys/kernel/random/boot_id").read_text().strip(),
              "kernel": os.uname().release, "cases": {}, "passed": False}
    with tempfile.TemporaryDirectory(prefix="mobile-verity-", dir="/run") as scratch:
        base = Path(scratch)
        source = base / "source"
        source.mkdir()
        marker = b"disposable verified filesystem marker\n"
        (source / "marker").write_bytes(marker)
        # Incompressible, non-secret deterministic payload spans multiple tree levels.
        (source / "payload").write_bytes(hashlib.shake_256(b"mobile-verity-test").digest(1048576))
        data, tree, mountpoint = base / "data", base / "tree", base / "mount"
        mountpoint.mkdir()
        run("mksquashfs", str(source), str(data), "-noappend", "-comp", "zstd",
            "-processors", "1", "-mem", "32M", "-all-root", "-quiet")
        original = data.read_bytes()
        require(len(original) % 4096 == 0 and len(original) < 2097152,
                "Unexpected fixture size")
        blocks = len(original) // 4096
        options = ["--no-superblock", "--format=1", "--hash=sha256", "--data-block-size=4096",
                   "--hash-block-size=4096", f"--data-blocks={blocks}", "--salt=" + "ab" * 32]
        tree.touch()
        result = run("veritysetup", "format", str(data), str(tree), *options)
        match = re.search(r"^Root hash:\s+([0-9a-f]{64})$", result.stdout, re.MULTILINE)
        require(match is not None, "Missing root hash")
        root_hash = match.group(1)
        original_tree = tree.read_bytes()
        require(4096 < len(original_tree) < 1048576, "Expected a bounded multi-level hash tree")
        report.update(data_bytes=len(original), hash_bytes=len(original_tree),
                      format=1, algorithm="sha256", block_size=4096)

        def case(label, damaged_data=False, damaged_tree=False, wrong_root=False):
            # No mapping or loop from another case survives into this mutation.
            db, hb = bytearray(original), bytearray(original_tree)
            if damaged_data:
                db[4096] ^= 1
            if damaged_tree:
                hb[0] ^= 1
            data.write_bytes(db)
            tree.write_bytes(hb)
            name = base.name + "-" + label
            mapper = Path("/dev/mapper") / name
            require(not mapper.exists(), "Mapper name collision")
            loops, opened, mounted = [], False, False
            try:
                for backing in (data, tree):
                    loop = run("losetup", "--find", "--show", "--read-only", str(backing)).stdout.strip()
                    require(re.fullmatch(r"/dev/loop\d+", loop) is not None, "Unexpected loop path")
                    loops.append(loop)
                    require(run("blockdev", "--getro", loop).stdout.strip() == "1", "Writable loop")
                selected_root = ("0" if root_hash[0] != "0" else "1") + root_hash[1:] if wrong_root else root_hash
                run("veritysetup", "open", loops[0], name, loops[1], selected_root, *options)
                opened = True
                require(run("blockdev", "--getro", str(mapper)).stdout.strip() == "1", "Writable mapper")
                table = run("dmsetup", "table", name).stdout.split()
                require(table[:3] == ["0", str(len(original) // 512), "verity"], "Unexpected target")
                # Exactly the ten mandatory arguments: no ignore_corruption,
                # check_at_most_once, FEC, or reboot/panic options.
                require(len(table) == 13 and table[3] == "1" and table[10] == "sha256",
                        "Unexpected verity options")
                expected_error = damaged_data or damaged_tree or wrong_root
                try:
                    actual = mapper.read_bytes()
                except OSError as exc:
                    require(expected_error and exc.errno == errno.EIO, f"Unexpected read error: {exc}")
                    read_result = "EIO"
                else:
                    require(not expected_error and actual == original, "Corruption escaped verification")
                    read_result = "exact match"
                status = run("dmsetup", "status", name).stdout.split()
                require(status[2:4] == ["verity", "C" if expected_error else "V"], "Unexpected target status")
                if not expected_error:
                    run("mount", "-t", "squashfs", "-o", "ro,nodev,nosuid,noexec", str(mapper), str(mountpoint))
                    mounted = True
                    require((mountpoint / "marker").read_bytes() == marker, "Verified mount content mismatch")
                    require((mountpoint / "payload").read_bytes() == (source / "payload").read_bytes(),
                            "Verified payload mismatch")
                report["cases"][label] = {"read": read_result, "status": status[3],
                                          "readonly": True, "squashfs_read": mounted}
            finally:
                if mounted:
                    run("umount", str(mountpoint))
                if opened:
                    run("veritysetup", "close", name)
                for loop in reversed(loops):
                    run("losetup", "--detach", loop)
            require(not mapper.exists(), "Mapper leaked")
            for backing in (data, tree):
                require(not run("losetup", "--associated", str(backing)).stdout.strip(), "Loop leaked")
            report["cases"][label]["cleaned_up"] = True

        case("good")
        case("bad-data", damaged_data=True)
        case("bad-tree", damaged_tree=True)
        case("wrong-root", wrong_root=True)
        case("restored")
    require(not base.exists(), "Fixture directory leaked")
    report.update(passed=True, cleaned_up=True)
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
