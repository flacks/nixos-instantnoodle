#!/usr/bin/env python3
"""Check the qualified Waydroid base images, optionally staging a new work directory."""

import argparse
import hashlib
import os
import shutil
import stat
import tempfile
from contextlib import ExitStack, contextmanager
from pathlib import Path

# Raw image hashes must agree with ../waydroid-surfaceflinger/display.patch.
# The older September vendor image used to build the HAL is different.
IMAGES = {
    "system.img": (1994985472, "ba4da2882999bc09a63eab5f2b02a77cdce13df0b72b98fea58a4d7ccb125f4d"),
    "vendor.img": (421629952, "6dbf79ef655804c3f5d6eebbcac13108fe3bb8c2448bae4c04528a63920ff533"),
}


def directory(path, *, private=False):
    if ".." in path.parts or path.resolve(strict=True) != path.absolute() or not path.is_dir():
        raise ValueError("expected a real directory without symlinks or traversal")
    info = path.stat()
    if private and (info.st_uid != os.geteuid() or info.st_mode & 0o077):
        raise ValueError("expected a private directory owned by the current user")


@contextmanager
def regular(path, size, *, private):
    # Inspect the inode before opening for I/O. A device, FIFO or symlink
    # disguised as an image must never receive a read.
    fd = os.open(path, os.O_PATH | os.O_NOFOLLOW)
    try:
        info = os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or info.st_size != size:
            raise ValueError(f"{path.name}: expected a single regular file of {size} bytes")
        if private and (info.st_uid != os.geteuid() or info.st_mode & 0o077):
            raise ValueError(f"{path.name}: expected a private staged image")
        with open(f"/proc/self/fd/{fd}", "rb") as stream:
            yield stream
        after = path.lstat()
        if not os.path.samestat(info, after) or info.st_ctime_ns != after.st_ctime_ns:
            raise ValueError(f"{path.name}: changed during verification")
    finally:
        os.close(fd)


@contextmanager
def verified_pair(source, *, staged=False):
    directory(source, private=staged)
    entries = set(os.listdir(source))
    if entries != set(IMAGES) and (staged or entries != set(IMAGES) | {"SHA256SUMS"}):
        raise ValueError("expected only the two base images")
    if not staged and "SHA256SUMS" in entries:
        manifest = "".join(f"{digest}  {name}\n" for name, (_, digest) in IMAGES.items()).encode()
        with regular(source / "SHA256SUMS", len(manifest), private=False) as stream:
            if stream.read() != manifest:
                raise ValueError("unexpected SHA256SUMS")
    with ExitStack() as files:
        streams = {}
        for name, (size, digest) in IMAGES.items():
            stream = files.enter_context(regular(source / name, size, private=staged))
            if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
                raise ValueError(f"{name}: SHA-256 mismatch")
            stream.seek(0)
            streams[name] = stream
        yield streams
    if set(os.listdir(source)) != entries:
        raise ValueError("image directory changed during verification")


def prepare(source, work=None):
    for path in (source, work):
        if path is None:
            continue
        absolute = path.absolute()
        if (
            absolute.is_relative_to("/var/lib/waydroid")
            or "/.local/share/waydroid/" in f"{absolute}/"
        ):
            raise ValueError("use detached staging and archive directories only")
    if work is None:
        with verified_pair(source):
            return

    directory(work.parent, private=True)
    if work.absolute().is_relative_to(source.absolute()) or os.path.lexists(work):
        raise ValueError("stage into a new directory outside the source")

    # Reserve the destination exclusively. Publish images/ only after the
    # source and a readback of the complete private copy have both passed.
    with tempfile.TemporaryDirectory(dir=work.parent) as temp:
        images = Path(temp) / "images"
        images.mkdir(mode=0o700)
        with verified_pair(source) as streams:
            for name, stream in streams.items():
                with (images / name).open("xb") as target:
                    os.fchmod(target.fileno(), 0o400)
                    shutil.copyfileobj(stream, target, 1024 * 1024)
                    target.flush()
                    os.fsync(target.fileno())
        with verified_pair(images, staged=True):
            pass
        work.mkdir(mode=0o700)
        images.rename(work / "images")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="detached base image directory")
    parser.add_argument("--stage", type=Path, metavar="NEW_WORK", help="create NEW_WORK/images")
    args = parser.parse_args()
    try:
        prepare(args.source, args.stage)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print(
        "Waydroid image pair staged and verified" if args.stage else "Waydroid image pair verified"
    )


if __name__ == "__main__":
    main()
