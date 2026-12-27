"""Verify or rehearse one owner's factory calibration in isolated scratch space."""

import argparse
import hashlib
import json
import os
import re
import stat
import sys
from contextlib import contextmanager
from pathlib import Path

SIZES = {"gf_persist_unlock.so": 296976, "gf_preprocess_unlock.so": 68}
MANIFEST_LIMIT = 4096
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
DIRECTORY = os.O_DIRECTORY | os.O_NOFOLLOW


def require(condition):
    if not condition:
        raise ValueError("Calibration rehearsal refused")


@contextmanager
def parent_fd(path):
    # Keep the parent pinned. Never resolve symlinks, including intermediate ones.
    require(path.anchor == "/" and ".." not in path.parts and path.name)
    require(not any(path.is_relative_to(root) for root in SYSTEM_PATHS))
    fd = os.open("/", DIRECTORY)
    try:
        for component in path.parts[1:-1]:
            child = os.open(component, DIRECTORY, dir_fd=fd)
            os.close(fd)
            fd = child
        yield fd
    finally:
        os.close(fd)


def read_private(path, limit):
    with parent_fd(path) as parent:
        entry = os.stat(path.name, dir_fd=parent, follow_symlinks=False)
        require(stat.S_ISREG(entry.st_mode))
        flags = os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_NOCTTY
        with os.fdopen(os.open(path.name, flags, dir_fd=parent), "rb") as stream:
            info = os.fstat(stream.fileno())
            require(
                stat.S_ISREG(info.st_mode)
                and info.st_uid == os.geteuid()
                and not info.st_mode & 0o077
                and info.st_nlink == 1
                and 0 < info.st_size <= limit
            )
            data = stream.read(limit + 1)
            require(len(data) == info.st_size)
            return data


def unique_fields(pairs):
    fields = dict(pairs)
    require(len(fields) == len(pairs))
    return fields


def verify(host, manifest, sources):
    require(re.fullmatch(r"[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?", host))
    metadata = json.loads(
        read_private(manifest, MANIFEST_LIMIT).decode("utf-8"),
        object_pairs_hook=unique_fields,
    )
    require(isinstance(metadata, dict))
    require(set(metadata) == {"format", "owner", "files"})
    require(type(metadata["format"]) is int and metadata["format"] == 1)
    require(metadata["owner"] == host)
    files = metadata["files"]
    require(isinstance(files, dict) and files.keys() == SIZES.keys())
    pair = {}
    for name, path in zip(SIZES, sources, strict=True):
        expected = files[name]
        require(isinstance(expected, dict) and set(expected) == {"size", "sha256"})
        require(type(expected["size"]) is int and expected["size"] == SIZES[name])
        data = read_private(path, SIZES[name])
        require(len(data) == SIZES[name])
        require(hashlib.sha256(data).hexdigest() == expected["sha256"])
        pair[name] = data
    return pair


def rehearse(output, pair):
    with parent_fd(output) as parent:
        info = os.fstat(parent)
        require(info.st_uid == os.geteuid() and stat.S_IMODE(info.st_mode) == 0o700)
        # mkdir is exclusive, including for an empty directory or dangling link.
        os.mkdir(output.name, 0o700, dir_fd=parent)
        fd = os.open(output.name, DIRECTORY, dir_fd=parent)
        try:
            for component in ("state", "mnt", "vendor", "persist", "data"):
                os.mkdir(component, 0o700, dir_fd=fd)
                child = os.open(component, DIRECTORY, dir_fd=fd)
                os.close(fd)
                fd = child
            for name, data in pair.items():
                flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW
                with os.fdopen(os.open(name, flags, 0o600, dir_fd=fd), "wb") as stream:
                    stream.write(data)
        finally:
            os.close(fd)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--check-for", required=True, metavar="HOST")
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("persist", type=Path)
    parser.add_argument("preprocess", type=Path)
    parser.add_argument("--output", type=Path, help="new private rehearsal directory")
    args = parser.parse_args()
    try:
        pair = verify(args.check_for, args.manifest, (args.persist, args.preprocess))
        if args.output is not None:
            os.umask(0o077)
            rehearse(args.output, pair)
    except (ValueError, OSError, RecursionError):
        print("event=calibration_refused", file=sys.stderr)
        return 1
    event = "calibration_rehearsed" if args.output else "calibration_verified"
    print(f"event={event}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
