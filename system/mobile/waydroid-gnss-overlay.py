"""Install or remove the qualified Waydroid GNSS overlay files."""
import argparse
import os
from pathlib import Path
import shutil
import tempfile

FILES = {
    'bin/hw/android.hardware.gnss-service.waydroid': 0o755,
    'etc/init/android.hardware.gnss-service.waydroid.rc': 0o644,
    'etc/vintf/manifest/android.hardware.gnss-service.waydroid.xml': 0o644,
}


def install(package, root):
    for name, mode in FILES.items():
        source = Path(package) / 'vendor' / name
        destination = root / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as temporary:
            staged = Path(temporary.name)
            try:
                with source.open('rb') as stream:
                    shutil.copyfileobj(stream, temporary)
                temporary.flush()
                os.fchmod(temporary.fileno(), mode)
                os.fsync(temporary.fileno())
                os.replace(staged, destination)
            finally:
                staged.unlink(missing_ok=True)


def remove(root):
    for name in FILES:
        (root / name).unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--root', default='/var/lib/waydroid/overlay/vendor')
    parser.add_argument('--package')
    parser.add_argument('--disable', action='store_true')
    args = parser.parse_args()
    root = Path(args.root)
    if args.disable:
        remove(root)
    else:
        if not args.package:
            parser.error('--package is required unless --disable is used')
        install(args.package, root)


if __name__ == '__main__':
    main()
