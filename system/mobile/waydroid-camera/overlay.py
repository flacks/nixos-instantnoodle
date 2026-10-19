"""Own only the qualified camera overlay files; preserve images and app data."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import tempfile


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def reconcile(root, package=None, manifest=None):
    state_dir = root / '.mobile-camera'
    state_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
    with (state_dir / 'lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        state_file = state_dir / 'state.json'
        state = json.loads(state_file.read_text()) if state_file.exists() else {}
        names = ['lib/camera.device@3.4-external-impl.so', 'etc/external_camera_config.xml']
        wanted = {name: digest(package / name) for name in names} if package else {}
        existing = {}
        for name in names:
            expected = wanted.get(name)
            dest = root / 'overlay/vendor' / name
            upper = root / 'overlay_rw/vendor' / name
            if upper.exists() or upper.is_symlink():
                raise RuntimeError('Writable overlay shadows the camera configuration')
            if dest.exists() or dest.is_symlink():
                if not stat.S_ISREG(dest.lstat().st_mode):
                    raise RuntimeError('Camera overlay is not a regular file')
                existing[name] = digest(dest)
                if existing[name] not in [expected, state.get('installed', {}).get(name)]:
                    raise RuntimeError('Preserve unmanaged camera overlay')
        images = {}
        supported = package is not None
        for name, expected in (manifest or {}).items():
            image = root / 'images' / name
            if not image.is_file():
                supported = False
                continue
            info = image.stat()
            identity = [info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns]
            before = state.get('images', {}).get(name, {})
            observed = before.get('observed') if before.get('identity') == identity else digest(image)
            after = image.stat()
            if identity != [after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns, after.st_ctime_ns]:
                raise RuntimeError('Android image changed during camera verification')
            images[name] = {'identity': identity, 'observed': observed}
            supported = supported and observed == expected
        if supported:
            for name in wanted:
                dest = root / 'overlay/vendor' / name
                dest.parent.mkdir(parents=True, exist_ok=True)
                with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as temporary:
                    staged = Path(temporary.name)
                    try:
                        with (package / name).open('rb') as source:
                            shutil.copyfileobj(source, temporary)
                        temporary.flush()
                        os.fchmod(temporary.fileno(), 0o644)
                        os.fsync(temporary.fileno())
                        os.replace(staged, dest)
                    finally:
                        staged.unlink(missing_ok=True)
            value = {'installed': wanted, 'images': images}
        else:
            for name in existing:
                (root / 'overlay/vendor' / name).unlink()
            value = {'installed': {}, 'images': images}
        with tempfile.NamedTemporaryFile(mode='w', dir=state_dir, delete=False) as temporary:
            staged = Path(temporary.name)
            try:
                json.dump(value, temporary)
                temporary.flush()
                os.fsync(temporary.fileno())
                os.replace(staged, state_file)
            finally:
                staged.unlink(missing_ok=True)
        print('Qualified camera overlay ready' if supported else 'Android images unqualified; camera overlay disabled')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path('/var/lib/waydroid'))
    parser.add_argument('--package', type=Path)
    parser.add_argument('--images', type=Path)
    parser.add_argument('--disable', action='store_true')
    args = parser.parse_args()
    if args.disable:
        if args.package or args.images: parser.error('--disable cannot install an overlay')
        reconcile(args.root)
        raise SystemExit(0)
    if not args.package or not args.images: parser.error('--package and --images are required')
    manifest = json.loads(args.images.read_text())
    if set(manifest) != {'system.img', 'vendor.img'} or not all(isinstance(v, str) and len(v) == 64 and all(c in '0123456789abcdef' for c in v) for v in manifest.values()):
        parser.error('Expected two pinned Android image hashes')
    reconcile(args.root, args.package, manifest)
