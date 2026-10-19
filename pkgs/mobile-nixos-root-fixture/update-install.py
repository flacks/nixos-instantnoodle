"""Fixture-only inactive-bundle writer with observable interruption points."""
import os
from pathlib import Path
import signal
import sys

source, target = map(Path, sys.argv[1:3])
stop = sys.argv[3]
assert stop in ('none', 'partial-root', 'boot-published', 'vbmeta-published')
assert target.is_dir() and not any(target.iterdir())


def checkpoint(name):
    if name == stop:
        print(name, flush=True)
        os.kill(os.getpid(), signal.SIGSTOP)
        raise RuntimeError('Stopped installer must not resume')


# Publish metadata last, with each file and containing directory synced. The
# caller separately chooses whether to trial this bundle. This is not a disk
# partition updater and never modifies the active bundle or a rollback floor.
for name in ('stage2_a.img', 'boot_a.img', 'vbmeta_a.img'):
    part = target / (name + '.partial')
    with (source / name).open('rb') as src, part.open('xb') as dst:
        while chunk := src.read(1024**2):
            dst.write(chunk)
            if name == 'stage2_a.img' and dst.tell() == 1024**2:
                dst.flush()
                checkpoint('partial-root')
        dst.flush()
        os.fsync(dst.fileno())
    part.replace(target / name)
    fd = os.open(target, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)
    if name == 'boot_a.img':
        checkpoint('boot-published')
    if name == 'vbmeta_a.img':
        checkpoint('vbmeta-published')
