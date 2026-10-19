"""Expose owner-provisioned G5 firmware without copying private sensor state."""

import hashlib
import json
import os
import stat
import sys
from pathlib import Path


def private_directory(path):
    info = path.lstat()
    if (
        not stat.S_ISDIR(info.st_mode)
        or info.st_uid != os.geteuid()
        or info.st_mode & 0o077
    ):
        raise ValueError(f"Expected a root-private directory: {path}")


def private_file(path, size=None, sha256=None):
    info = path.lstat()
    if (
        not stat.S_ISREG(info.st_mode)
        or info.st_uid != os.geteuid()
        or info.st_mode & 0o077
        or info.st_nlink != 1
        or (size is not None and info.st_size != size)
    ):
        raise ValueError(f"Invalid private file: {path.name}")
    if sha256 is not None and hashlib.sha256(path.read_bytes()).hexdigest() != sha256:
        raise ValueError(f"Firmware digest mismatch: {path.name}")


def prepare(root, destination, manifest, earlier_paths=()):
    private_directory(root)
    private_directory(root / "firmware")
    private_directory(root / "state")
    calibration = root / "state/mnt/vendor/persist/data"
    for parent in reversed(calibration.relative_to(root).parents):
        private_directory(root / parent)
    private_directory(calibration)
    private_file(calibration / "gf_persist_unlock.so", size=296976)
    private_file(calibration / "gf_preprocess_unlock.so", size=68)

    # Validate the complete input and all destinations before publishing links.
    # Never replace files or links installed by another firmware provider.
    for name, expected in manifest.items():
        private_file(root / "firmware" / name, **expected)
        for directory in earlier_paths:
            candidate = directory / name
            if candidate.exists() and (
                not candidate.is_file()
                or candidate.stat().st_size != expected["size"]
                or hashlib.sha256(candidate.read_bytes()).hexdigest()
                != expected["sha256"]
            ):
                raise ValueError(f"Conflicting firmware in earlier search path: {name}")
        target = destination / name
        if os.path.lexists(target) and (
            not target.is_symlink()
            or os.readlink(target) != str(root / "firmware" / name)
        ):
            raise ValueError(f"Firmware destination is already owned: {name}")
    for name in manifest:
        target = destination / name
        if not os.path.lexists(target):
            target.symlink_to(root / "firmware" / name)


def main():
    if os.geteuid() != 0:
        raise PermissionError("Fingerprint setup must run as root")
    root = Path(sys.argv[1])
    manifest = json.loads(Path(sys.argv[2]).read_text())
    release = os.uname().release
    custom = Path("/sys/module/firmware_class/parameters/path").read_text().strip()
    earlier = ([Path(custom)] if custom else []) + [
        Path("/lib/firmware/updates") / release,
        Path("/lib/firmware/updates"),
        Path("/lib/firmware") / release,
    ]
    prepare(root, Path("/lib/firmware"), manifest, earlier)
    print(f"event=fingerprint_firmware_ready files={len(manifest)}")


if __name__ == "__main__":
    main()
