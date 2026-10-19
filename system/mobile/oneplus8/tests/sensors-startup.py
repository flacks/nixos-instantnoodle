"""Exercise stale firmware-link recovery without a phone or private registry."""
import importlib.util
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    'sensors', Path(__file__).resolve().parents[1] / 'sensors.py')
sensors = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sensors)


class StartupState(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory(
            prefix='sensor-startup-', dir=os.environ.get('TMPDIR', '/dev/shm'))
        self.addCleanup(self.scratch.cleanup)
        self.root = Path(self.scratch.name)
        self.firmware = self.root / 'firmware'
        self.firmware.mkdir()
        for name, path in {'STATE': 'state.json', 'SELECTOR': 'configured',
                           'LINK': 'link', 'RUNTIME': 'runtime'}.items():
            context = patch.object(sensors, name, self.root / path)
            context.start()
            self.addCleanup(context.stop)
        sensors.RUNTIME.mkdir()

    def test_clean_start(self):
        sensors.prepare_start(self.firmware)

    def test_exact_firmware_link_surviving_reboot(self):
        sensors.LINK.symlink_to(self.firmware)
        sensors.prepare_start(self.firmware)
        self.assertFalse(sensors.LINK.is_symlink())
        self.assertTrue(self.firmware.is_dir())

    def test_foreign_link_is_preserved(self):
        sensors.LINK.symlink_to(self.root / 'different-firmware')
        with self.assertRaises(RuntimeError):
            sensors.prepare_start(self.firmware)
        self.assertEqual(os.readlink(sensors.LINK), str(self.root / 'different-firmware'))

    def test_regular_file_is_preserved(self):
        sensors.LINK.write_text('unrelated')
        with self.assertRaises(RuntimeError):
            sensors.prepare_start(self.firmware)
        self.assertEqual(sensors.LINK.read_text(), 'unrelated')

    def test_current_boot_state_prevents_cleanup(self):
        for owned in (sensors.STATE, sensors.SELECTOR, sensors.RUNTIME / 'root'):
            with self.subTest(owned=owned.name):
                sensors.LINK.symlink_to(self.firmware)
                owned.write_text('active state')
                with self.assertRaises(RuntimeError):
                    sensors.prepare_start(self.firmware)
                self.assertTrue(sensors.LINK.is_symlink())
                owned.unlink()
                sensors.LINK.unlink()

    def test_dangling_runtime_root_prevents_cleanup(self):
        (sensors.RUNTIME / 'root').symlink_to(self.root / 'missing')
        with self.assertRaises(RuntimeError):
            sensors.prepare_start(self.firmware)


if __name__ == '__main__':
    unittest.main()
