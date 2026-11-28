#!/usr/bin/env python3
"""Manage the qualified Android HWC overlay without changing images or app data."""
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
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def read_state(path):
    try:
        value = json.loads(path.read_text())
        return value if isinstance(value, dict) else {}
    except (FileNotFoundError, ValueError):
        return {}


def atomic_json(path, value):
    with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, delete=False) as stream:
        temporary = Path(stream.name)
        try:
            json.dump(value, stream)
            stream.flush()
            os.fsync(stream.fileno())
            os.replace(temporary, path)
        finally:
            temporary.unlink(missing_ok=True)


def image_identity(path):
    info = path.stat()
    return [info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns]


def reconcile(root, library, manifest):
    state_dir = root / ".mobile-hwcomposer"
    state_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
    with (state_dir / "lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        state_file = state_dir / "state.json"
        state = read_state(state_file)
        destination = root / "overlay/vendor/lib64/hw/hwcomposer.waydroid.so"
        upper = root / "overlay_rw/vendor/lib64/hw/hwcomposer.waydroid.so"
        wanted = digest(library) if library else None
        actual = None
        if destination.exists() or destination.is_symlink():
            if not stat.S_ISREG(destination.lstat().st_mode):
                raise RuntimeError("Refusing non-regular HWC overlay")
            actual = digest(destination)
        owned = actual is not None and actual in (state.get("installed_sha256"), wanted)
        if actual and not owned:
            raise RuntimeError("HWC overlay is unmanaged; preserve it and resolve the conflict")

        supported = False
        cache = {}
        if library:
            supported = True
            old_cache = state.get("images", {})
            for name, expected in manifest.items():
                image = root / "images" / name
                if not image.is_file():
                    supported = False
                    continue
                identity = image_identity(image)
                previous = old_cache.get(name, {}) if isinstance(old_cache, dict) else {}
                if previous.get("identity") == identity and previous.get("expected") == expected:
                    observed = previous.get("observed")
                else:
                    observed = digest(image)
                    if image_identity(image) != identity:
                        raise RuntimeError("Android image changed during verification")
                cache[name] = {"identity": identity, "expected": expected, "observed": observed}
                accepted = observed in expected if isinstance(expected, list) else observed == expected
                supported = supported and accepted

        if not supported:
            if owned:
                destination.unlink()
            atomic_json(state_file, {"images": cache})
            print("HWC overlay disabled" if not library else "Android images unqualified; using stock HWC")
            return
        if upper.exists() or upper.is_symlink():
            raise RuntimeError("Writable vendor overlay shadows the HWC library")
        if actual != wanted:
            destination.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as stream:
                temporary = Path(stream.name)
                try:
                    with library.open("rb") as source:
                        shutil.copyfileobj(source, stream)
                    stream.flush()
                    os.fchmod(stream.fileno(), 0o644)
                    os.fsync(stream.fileno())
                    os.replace(temporary, destination)
                finally:
                    temporary.unlink(missing_ok=True)
        atomic_json(state_file, {"installed_sha256": wanted, "images": cache})
        print("Qualified HWC overlay ready")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path("/var/lib/waydroid"))
    parser.add_argument("--library", type=Path)
    parser.add_argument("--images", type=Path)
    args = parser.parse_args()
    if bool(args.library) != bool(args.images):
        parser.error("--library and --images must be supplied together")
    manifest = json.loads(args.images.read_text()) if args.images else {}
    if args.library:
        if not isinstance(manifest, dict) or set(manifest) != {"system.img", "vendor.img"}:
            parser.error("Expected pinned hashes for system.img and vendor.img")
        for name, expected in manifest.items():
            hashes = [expected] if isinstance(expected, str) else expected
            if not isinstance(hashes, list) or not hashes or not all(
                isinstance(value, str) and len(value) == 64 and
                all(character in "0123456789abcdef" for character in value)
                for value in hashes
            ):
                parser.error(f"Invalid pinned hashes for {name}")
    reconcile(args.root, args.library, manifest)


if __name__ == "__main__":
    main()
