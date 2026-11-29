"""Own only the qualified camera overlay files; preserve images and app data."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import tempfile


IMAGE_NAMES = ("system.img", "vendor.img")


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


CAMERA_FILES = (
    "lib/camera.device@3.4-external-impl.so", "etc/external_camera_config.xml",
    "lib/hw/gralloc.gbm.so", "lib64/hw/gralloc.gbm.so",
)
ENCODER_FILES = ("lib/libstagefrighthw.so", "etc/media_codecs.xml", "etc/media_profiles_V1_0.xml")


# The Android framework in these images searches vendor_extra for camcorder
# profiles. Vendor components also use their conventional /vendor/etc copy.
FRAMEWORK_PROFILES = 'vendor_extra/etc/media_profiles_V1_0.xml'


def overlay_paths(root, name):
    if name == FRAMEWORK_PROFILES:
        return root / 'overlay' / name, root / 'overlay_rw/system' / name
    return root / 'overlay/vendor' / name, root / 'overlay_rw/vendor' / name


def reconcile(root, package=None, manifest=None, *, encoder=False):
    pairs = []
    if package is not None:
        pairs = manifest if isinstance(manifest, list) else [manifest]
        if not pairs or any(
            not isinstance(pair, dict)
            or set(pair) != set(IMAGE_NAMES)
            or any(not isinstance(value, str) or re.fullmatch(r'[0-9a-f]{64}', value) is None
                   for value in pair.values())
            for pair in pairs
        ):
            raise ValueError('Expected qualified Android image pairs with pinned hashes')

    state_dir = root / ('.mobile-venus-encoder' if encoder else '.mobile-camera')
    if encoder and not package and not (state_dir / 'state.json').exists():
        return False
    state_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
    with (state_dir / 'lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        state_file = state_dir / 'state.json'
        state = json.loads(state_file.read_text()) if state_file.exists() else {}
        names = ENCODER_FILES if encoder else CAMERA_FILES
        sources = {name: name for name in names}
        if encoder:
            sources[FRAMEWORK_PROFILES] = 'etc/media_profiles_V1_0.xml'
        wanted = {name: digest(package / source) for name, source in sources.items()} if package else {}
        existing = {}
        for name in sources:
            expected = wanted.get(name)
            dest, upper = overlay_paths(root, name)
            if upper.exists() or upper.is_symlink():
                raise RuntimeError('Writable overlay shadows the camera configuration')
            if dest.exists() or dest.is_symlink():
                if not stat.S_ISREG(dest.lstat().st_mode):
                    raise RuntimeError('Camera overlay is not a regular file')
                existing[name] = digest(dest)
                if existing[name] not in [expected, state.get('installed', {}).get(name)]:
                    raise RuntimeError('Preserve unmanaged camera overlay')
        images = {}
        for name in IMAGE_NAMES if pairs else ():
            image = root / 'images' / name
            if not image.is_file():
                continue
            info = image.stat()
            identity = [info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns]
            before = state.get('images', {}).get(name, {})
            observed = before.get('observed') if before.get('identity') == identity else digest(image)
            after = image.stat()
            if identity != [after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns, after.st_ctime_ns]:
                raise RuntimeError('Android image changed during camera verification')
            images[name] = {'identity': identity, 'observed': observed}
        supported = {name: image['observed'] for name, image in images.items()} in pairs
        if supported:
            for name in wanted:
                dest, _ = overlay_paths(root, name)
                dest.parent.mkdir(parents=True, exist_ok=True)
                with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as temporary:
                    staged = Path(temporary.name)
                    try:
                        with (package / sources[name]).open('rb') as source:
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
                dest, _ = overlay_paths(root, name)
                dest.unlink()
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
        print(f"{'Encoder' if encoder else 'Camera'} overlay {'ready' if supported else 'disabled'}")
        return supported


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path('/var/lib/waydroid'))
    parser.add_argument('--package', type=Path)
    parser.add_argument('--images', type=Path)
    parser.add_argument('--disable', action='store_true')
    parser.add_argument('--encoder', action='store_true')
    args = parser.parse_args()
    if args.disable:
        if args.package or args.images: parser.error('--disable cannot install an overlay')
        reconcile(args.root, encoder=args.encoder)
        raise SystemExit(0)
    if not args.package or not args.images: parser.error('--package and --images are required')
    try:
        reconcile(args.root, args.package, json.loads(args.images.read_text()), encoder=args.encoder)
    except ValueError as error:
        parser.error(str(error))
