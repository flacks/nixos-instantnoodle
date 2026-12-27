# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify saved IMX586 measurements and optionally export private mkPhone inputs."""

import argparse
import hashlib
import json
import os
import re
import stat
import struct
import sys
from contextlib import contextmanager
from pathlib import Path

ROOT = Path(__file__).resolve().parent
DIRECTORY = os.O_DIRECTORY | os.O_NOFOLLOW
SYSTEM_PATHS = (
    "/dev",
    "/etc",
    "/lib",
    "/mnt/vendor",
    "/nix",
    "/persist",
    "/proc",
    "/run",
    "/sys",
    "/usr",
    "/var/lib",
    "/vendor",
)


def require(condition):
    if not condition:
        raise ValueError("Invalid camera calibration")


@contextmanager
def parent_fd(path):
    require(path.anchor == "/" and path.name and ".." not in path.parts)
    require(not any(path.is_relative_to(root) for root in SYSTEM_PATHS))
    parent = os.open("/", DIRECTORY)
    try:
        for name in path.parts[1:-1]:
            child = os.open(name, DIRECTORY, dir_fd=parent)
            os.close(parent)
            parent = child
        yield parent
    finally:
        os.close(parent)


def read_private(path, limit, seen):
    with parent_fd(path) as parent:
        entry = os.stat(path.name, dir_fd=parent, follow_symlinks=False)
        require(stat.S_ISREG(entry.st_mode))
        flags = os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_NOCTTY
        with os.fdopen(os.open(path.name, flags, dir_fd=parent), "rb") as stream:
            info = os.fstat(stream.fileno())
            require(
                os.path.samestat(entry, info)
                and info.st_uid == os.geteuid()
                and not info.st_mode & 0o077
                and info.st_nlink == 1
                and 0 < info.st_size <= limit
            )
            identity = (info.st_dev, info.st_ino)
            require(identity not in seen)
            seen.add(identity)
            data = stream.read(limit + 1)
            require(len(data) == info.st_size)
            return data


def unique_fields(pairs):
    fields = dict(pairs)
    require(len(fields) == len(pairs))
    return fields


def verify(args):
    from factory import LSC_PHYSICAL_SIZE
    from software_profile import software_profile

    hostname = r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?"
    require(re.fullmatch(hostname, args.check_for))
    seen = set()
    manifest = json.loads(
        read_private(args.manifest, 4096, seen).decode("utf-8"),
        object_pairs_hook=unique_fields,
    )
    require(isinstance(manifest, dict) and type(manifest.get("format")) is int)
    af = read_private(args.af1, 4, seen)
    lsc = read_private(args.lsc1, LSC_PHYSICAL_SIZE, seen)
    if args.af2 is not None:
        require(af == read_private(args.af2, 4, seen))
        require(lsc == read_private(args.lsc2, LSC_PHYSICAL_SIZE, seen))
    # Include all four physical padding bytes in the comparison and hash.
    digest = hashlib.sha256(lsc).hexdigest()
    require(
        manifest == {
            "format": 1,
            "owner": args.check_for,
            "af_sha256": hashlib.sha256(af).hexdigest(),
            "lsc_sha256": digest,
        }
    )
    require(len(af) == 4)
    macro, infinity = struct.unpack("<hh", af)
    require(0 <= infinity < macro <= 1023)
    # Use the actual software-ISP decoder, padded table and gain limits.
    tuning = json.loads((ROOT / "imx586-lsc40-development.json").read_text())
    software_profile(tuning, lsc)
    shading = {
        "target": args.check_for,
        "sensor": "imx586",
        "lsc": lsc.hex(),
        "lsc_sha256": digest,
    }
    return {
        "camera-calibration.nix": f"{{ infinity = {infinity}; macro = {macro}; }}\n",
        "camera-lsc.json": json.dumps(shading) + "\n",
    }


def export(output, files):
    with parent_fd(output) as parent:
        info = os.fstat(parent)
        require(info.st_uid == os.geteuid() and stat.S_IMODE(info.st_mode) == 0o700)
        os.mkdir(output.name, 0o700, dir_fd=parent)
        fd = os.open(output.name, DIRECTORY, dir_fd=parent)
        try:
            for name, data in files.items():
                flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW
                with os.fdopen(os.open(name, flags, 0o600, dir_fd=fd), "w") as stream:
                    stream.write(data)
        finally:
            os.close(fd)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--check-for", required=True, metavar="HOST")
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("af1", type=Path)
    parser.add_argument("lsc1", type=Path)
    parser.add_argument("af2", type=Path, nargs="?")
    parser.add_argument("lsc2", type=Path, nargs="?")
    parser.add_argument("--output", type=Path, help="new private scratch directory")
    args = parser.parse_args()
    if (args.af2 is None) != (args.lsc2 is None):
        parser.error("Provide both repeated measurements or neither")
    try:
        files = verify(args)
        if args.output is not None:
            export(args.output, files)
    except (ValueError, OSError, RecursionError):
        print("event=camera_calibration_refused", file=sys.stderr)
        return 1
    print("event=camera_calibration_" + ("exported" if args.output else "verified"))
    return 0


if __name__ == "__main__":
    # Isolated Python omits the trusted script directory from the module path.
    sys.path.insert(0, str(ROOT))
    sys.exit(main())
