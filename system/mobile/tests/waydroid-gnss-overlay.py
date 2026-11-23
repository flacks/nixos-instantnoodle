#!/usr/bin/env python3
"""Test staging and removal of the Waydroid GNSS overlay."""

import importlib.util
from pathlib import Path
import tempfile

SOURCE = Path(__file__).resolve().parents[1] / 'waydroid-gnss-overlay.py'
spec = importlib.util.spec_from_file_location('overlay', SOURCE)
overlay = importlib.util.module_from_spec(spec)
spec.loader.exec_module(overlay)

with tempfile.TemporaryDirectory() as directory:
    base = Path(directory)
    package = base / 'package'
    root = base / 'overlay'
    for name, mode in overlay.FILES.items():
        path = package / 'vendor' / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(name.encode())
        path.chmod(mode)
    overlay.install(package, root)
    for name, mode in overlay.FILES.items():
        path = root / name
        assert path.read_bytes() == name.encode()
        assert path.stat().st_mode & 0o777 == mode
    overlay.remove(root)
    assert not any((root / name).exists() for name in overlay.FILES)

print('PASS: GNSS overlay files are staged atomically with fixed modes and removed cleanly')
