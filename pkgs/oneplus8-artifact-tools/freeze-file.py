#!/usr/bin/env python3
"""Freeze one pinned regular file and verify its SHA-256."""

import argparse
import hashlib
import os
import re
import stat
import sys


READ_FLAGS = os.O_RDONLY | os.O_CLOEXEC
PATH_FLAGS = os.O_PATH | os.O_NOFOLLOW | os.O_CLOEXEC


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True)
    parser.add_argument("--sha256", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    if not re.fullmatch(r"[0-9a-f]{64}", args.sha256):
        parser.error("--sha256 must be 64 lowercase hexadecimal characters")

    path_fd = os.open(args.source, PATH_FLAGS)
    try:
        path_stat = os.fstat(path_fd)
        if not stat.S_ISREG(path_stat.st_mode):
            raise ValueError("source is not a regular file")
        source_fd = os.open(f"/proc/self/fd/{path_fd}", READ_FLAGS)
        source_stat = os.fstat(source_fd)
        if (source_stat.st_dev, source_stat.st_ino) != (path_stat.st_dev, path_stat.st_ino):
            raise ValueError("source identity changed while pinning")
    finally:
        os.close(path_fd)

    output_flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC
    try:
        output_fd = os.open(args.output, output_flags, 0o400)
        try:
            digest = hashlib.sha256()
            while chunk := os.read(source_fd, 1024 * 1024):
                digest.update(chunk)
                view = memoryview(chunk)
                while view:
                    written = os.write(output_fd, view)
                    view = view[written:]
            os.fsync(output_fd)
        finally:
            os.close(output_fd)
    finally:
        os.close(source_fd)

    actual = digest.hexdigest()
    if actual != args.sha256:
        os.unlink(args.output)
        raise ValueError("source digest mismatch")
    print(f"FROZEN_SHA256={actual}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError) as error:
        print(f"file freeze failed: {error}", file=sys.stderr)
        sys.exit(1)
