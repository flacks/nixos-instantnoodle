#!/usr/bin/env python3
"""Verify and freeze one exact SHA256SUMS artifact set."""

import argparse
import hashlib
import os
import re
import stat
import sys


LINE = re.compile(rb"^([0-9a-f]{64})  ([A-Za-z0-9._-]+)$")
READ_FLAGS = os.O_RDONLY | os.O_CLOEXEC
PATH_FLAGS = os.O_PATH | os.O_NOFOLLOW | os.O_CLOEXEC


def open_pinned_regular_at(directory_fd: int, name: str) -> int:
    path_fd = os.open(name, PATH_FLAGS, dir_fd=directory_fd)
    try:
        path_stat = os.fstat(path_fd)
        if not stat.S_ISREG(path_stat.st_mode):
            raise ValueError(f"artifact is not a regular file: {name}")
        read_fd = os.open(f"/proc/self/fd/{path_fd}", READ_FLAGS)
        read_stat = os.fstat(read_fd)
        if (read_stat.st_dev, read_stat.st_ino) != (path_stat.st_dev, path_stat.st_ino):
            os.close(read_fd)
            raise ValueError(f"artifact identity changed while pinning: {name}")
        return read_fd
    finally:
        os.close(path_fd)


def read_all(fd: int) -> bytes:
    chunks = []
    while chunk := os.read(fd, 1024 * 1024):
        chunks.append(chunk)
    return b"".join(chunks)


def write_all(fd: int, data: bytes) -> None:
    view = memoryview(data)
    while view:
        written = os.write(fd, view)
        view = view[written:]


def freeze_and_hash(source_fd: int, destination_fd: int) -> str:
    digest = hashlib.sha256()
    while chunk := os.read(source_fd, 1024 * 1024):
        digest.update(chunk)
        view = memoryview(chunk)
        while view:
            written = os.write(destination_fd, view)
            view = view[written:]
    os.fsync(destination_fd)
    return digest.hexdigest()


def create_frozen_file(directory_fd: int, name: str) -> int:
    flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC
    return os.open(name, flags, 0o400, dir_fd=directory_fd)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verify and freeze an exact allowlisted SHA256SUMS manifest"
    )
    parser.add_argument("--directory", required=True)
    parser.add_argument("--manifest-sha256", required=True)
    parser.add_argument("--freeze-directory", required=True)
    parser.add_argument("artifact", nargs="+")
    args = parser.parse_args()

    if not re.fullmatch(r"[0-9a-f]{64}", args.manifest_sha256):
        parser.error("--manifest-sha256 must be 64 lowercase hexadecimal characters")
    if len(args.artifact) != len(set(args.artifact)):
        parser.error("artifact allowlist contains duplicates")
    if any(not re.fullmatch(r"[A-Za-z0-9._-]+", name) for name in args.artifact):
        parser.error("artifact names must be plain basenames")

    directory_fd = os.open(args.directory, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
    try:
        manifest_fd = open_pinned_regular_at(directory_fd, "SHA256SUMS")
        try:
            manifest_bytes = read_all(manifest_fd)
        finally:
            os.close(manifest_fd)

        actual_manifest = hashlib.sha256(manifest_bytes).hexdigest()
        if actual_manifest != args.manifest_sha256:
            raise ValueError("manifest digest mismatch")

        parsed: list[tuple[str, str]] = []
        for raw_line in manifest_bytes.splitlines():
            match = LINE.fullmatch(raw_line)
            if match is None:
                raise ValueError("manifest contains a non-canonical or unsafe entry")
            parsed.append((match.group(2).decode("ascii"), match.group(1).decode("ascii")))
        names = [name for name, _digest in parsed]
        if names != args.artifact:
            raise ValueError(
                f"manifest artifact list/order differs: {names!r} != {args.artifact!r}"
            )

        os.mkdir(args.freeze_directory, 0o700)
        frozen_fd = os.open(
            args.freeze_directory,
            os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC,
        )
        try:
            frozen_manifest_fd = create_frozen_file(frozen_fd, "SHA256SUMS")
            try:
                write_all(frozen_manifest_fd, manifest_bytes)
                os.fsync(frozen_manifest_fd)
            finally:
                os.close(frozen_manifest_fd)

            for name, expected in parsed:
                source_fd = open_pinned_regular_at(directory_fd, name)
                destination_fd = create_frozen_file(frozen_fd, name)
                try:
                    actual = freeze_and_hash(source_fd, destination_fd)
                finally:
                    os.close(destination_fd)
                    os.close(source_fd)
                if actual != expected:
                    raise ValueError(f"artifact digest mismatch: {name}")
                print(f"{name}: OK")
        finally:
            os.close(frozen_fd)
    finally:
        os.close(directory_fd)

    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError) as error:
        print(f"manifest verification failed: {error}", file=sys.stderr)
        sys.exit(1)
