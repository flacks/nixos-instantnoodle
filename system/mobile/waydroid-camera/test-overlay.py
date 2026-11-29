import hashlib
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('camera_overlay', Path(__file__).with_name('overlay.py'))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
NAMES = ["lib/camera.device@3.4-external-impl.so", "etc/external_camera_config.xml",
         "lib/hw/gralloc.gbm.so", "lib64/hw/gralloc.gbm.so"]


class OverlayTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / 'root'
        self.package = Path(self.temp.name) / 'package'
        self.manifest = {}
        for name in NAMES:
            path = self.package / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
        for name in ['system.img', 'vendor.img']:
            path = self.root / 'images' / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
            self.manifest[name] = hashlib.sha256(path.read_bytes()).hexdigest()

    def reconcile(self): module.reconcile(self.root, self.package, self.manifest)

    def test_qualified_overlay_is_repeatable(self):
        self.reconcile(); self.reconcile()
        for name in NAMES:
            self.assertEqual((self.root / 'overlay/vendor' / name).read_bytes(), (self.package / name).read_bytes())

    def test_changed_or_missing_image_removes_owned_overlay(self):
        self.reconcile()
        (self.root / 'images/vendor.img').write_bytes(b'new image')
        self.reconcile()
        for name in NAMES:
            self.assertFalse((self.root / 'overlay/vendor' / name).exists())
        (self.root / 'images/vendor.img').unlink()
        self.reconcile()

    def test_requires_a_complete_qualified_image_pair(self):
        alternative = {
            name: hashlib.sha256(("updated " + name).encode()).hexdigest()
            for name in self.manifest
        }
        pairs = [self.manifest, alternative]
        overlay = self.root / 'overlay/vendor' / NAMES[0]
        module.reconcile(self.root, self.package, pairs)
        self.assertTrue(overlay.is_file())

        (self.root / 'images/vendor.img').write_bytes(b'updated vendor.img')
        module.reconcile(self.root, self.package, pairs)
        self.assertFalse(overlay.exists())

        (self.root / 'images/system.img').write_bytes(b'updated system.img')
        module.reconcile(self.root, self.package, pairs)
        self.assertTrue(overlay.is_file())

    def test_unmanaged_and_shadowed_files_are_preserved(self):
        self.reconcile()
        dest = self.root / 'overlay/vendor' / NAMES[0]
        dest.write_bytes(b'user configuration')
        with self.assertRaises(RuntimeError): self.reconcile()
        self.assertEqual(dest.read_bytes(), b'user configuration')

    def test_writable_upper_layer_is_rejected(self):
        upper = self.root / 'overlay_rw/vendor' / NAMES[1]
        upper.parent.mkdir(parents=True)
        upper.write_bytes(b'user configuration')
        with self.assertRaises(RuntimeError): self.reconcile()
        self.assertEqual(upper.read_bytes(), b'user configuration')

    def test_encoder_ownership_is_independent_of_camera(self):
        self.reconcile()
        for name in module.ENCODER_FILES:
            path = self.package / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
        module.reconcile(self.root, self.package, self.manifest, encoder=True)
        for name in module.ENCODER_FILES:
            self.assertTrue((self.root / "overlay/vendor" / name).is_file())
        (self.root / "images/vendor.img").write_bytes(b"unqualified")
        module.reconcile(self.root, self.package, self.manifest, encoder=True)
        for name in module.ENCODER_FILES:
            self.assertFalse((self.root / "overlay/vendor" / name).exists())
        self.assertTrue((self.root / "overlay/vendor" / NAMES[0]).is_file())

    def test_installs_profiles_in_android_framework_search_path(self):
        for name in module.ENCODER_FILES:
            path = self.package / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
        module.reconcile(self.root, self.package, self.manifest, encoder=True)
        profiles = self.root / 'overlay/vendor_extra/etc/media_profiles_V1_0.xml'
        self.assertEqual(profiles.read_bytes(), (self.package / 'etc/media_profiles_V1_0.xml').read_bytes())
        shadow = self.root / 'overlay_rw/system/vendor_extra/etc/media_profiles_V1_0.xml'
        shadow.parent.mkdir(parents=True)
        shadow.write_bytes(b'owner customization')
        with self.assertRaises(RuntimeError):
            module.reconcile(self.root, self.package, self.manifest, encoder=True)
        self.assertEqual(shadow.read_bytes(), b'owner customization')
        shadow.unlink()
        module.reconcile(self.root, encoder=True)
        self.assertFalse(profiles.exists())

    def test_disabled_encoder_preserves_unmanaged_registry(self):
        dest = self.root / "overlay/vendor/etc/media_codecs.xml"
        dest.parent.mkdir(parents=True)
        dest.write_bytes(b"existing customization")
        module.reconcile(self.root, encoder=True)
        self.assertEqual(dest.read_bytes(), b"existing customization")

    def test_disable_removes_only_owned_overlay(self):
        self.reconcile()
        module.reconcile(self.root)
        for name in NAMES:
            self.assertFalse((self.root / 'overlay/vendor' / name).exists())
        (self.root / 'overlay/vendor' / NAMES[0]).write_bytes(b'user file')
        with self.assertRaises(RuntimeError): module.reconcile(self.root)
        self.assertEqual((self.root / 'overlay/vendor' / NAMES[0]).read_bytes(), b'user file')


if __name__ == '__main__': unittest.main()
