"""Expose the qualified Venus encoder exclusively to Android's mediacodec UID."""
import argparse
import json
import os
from pathlib import Path
import stat
import tempfile

ALIAS = Path("/dev/waydroid-camera/venus-encoder")
MEDIA_CODEC_UID = 1046

def prepare(enable, alias=ALIAS, sysfs=Path("/sys/class/video4linux"), devices=Path("/dev")):
    if alias.is_symlink():
        raise RuntimeError("Preserve unmanaged encoder symlink")
    if alias.exists():
        info = alias.lstat()
        if not stat.S_ISCHR(info.st_mode) or info.st_uid != MEDIA_CODEC_UID or stat.S_IMODE(info.st_mode) != 0o600:
            raise RuntimeError("Preserve unmanaged encoder node")
    if not enable:
        alias.unlink(missing_ok=True)
        return
    encoder, = [p.parent for p in sysfs.glob("video*/name") if p.read_text().strip() == "qcom-venus-encoder"]
    node = (devices / encoder.name).stat()
    major, minor = map(int, (encoder / "dev").read_text().split(":"))
    if not stat.S_ISCHR(node.st_mode) or node.st_rdev != os.makedev(major, minor):
        raise RuntimeError("Venus encoder device changed")
    if alias.exists() and alias.stat().st_rdev == node.st_rdev:
        return
    with tempfile.TemporaryDirectory(dir=alias.parent) as directory:
        staged = Path(directory) / "encoder"
        os.mknod(staged, stat.S_IFCHR | 0o600, node.st_rdev)
        os.chown(staged, MEDIA_CODEC_UID, MEDIA_CODEC_UID)
        os.replace(staged, alias)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--state", type=Path)
    args = parser.parse_args()
    installed = json.loads(args.state.read_text())["installed"] if args.state and args.state.exists() else {}
    prepare("lib/libstagefrighthw.so" in installed)
