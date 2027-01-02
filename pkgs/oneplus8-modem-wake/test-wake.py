"""Exercise the system sleep helper with a fake PCI and MHI topology."""

import os
from pathlib import Path
import sys
import subprocess
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wake


class ModemWake(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        base = Path(tmp.name).resolve()
        self.sys = base / "sys"
        self.run_dir = base / "run"
        self.run_dir.mkdir(mode=0o700)
        self.marker = self.run_dir / "restore"
        self.parent = self.sys / wake.TOPOLOGY
        self.modem = self.parent / "mhi8"
        self.wifi = self.sys / "devices/wifi/mhi1"
        self.control = self.modem / "power/wakeup"
        for p in (self.parent, self.wifi, self.modem, self.modem / "mhi8_IPCR"):
            (p / "power").mkdir(parents=True)
            (p / "power/wakeup").write_bytes(wake.ON)
        pci = self.sys / "bus/pci"
        (pci / "devices").mkdir(parents=True)
        (pci / "devices" / wake.PCI).symlink_to(self.parent)
        driver = pci / "drivers/mhi-pci-generic"
        driver.mkdir(parents=True)
        (self.parent / "driver").symlink_to(driver)
        for name, value in wake.IDS.items():
            (self.parent / name).write_text(value + "\n")
        mhi = self.sys / "bus/mhi"
        (mhi / "devices").mkdir(parents=True)
        for child in (self.modem, self.wifi):
            (mhi / "devices" / child.name).symlink_to(child)
            (child / "subsystem").symlink_to(mhi)
        self.writes = []
        self.real_write = os.write
        self.enterContext(patch.multiple(wake, RUN=self.run_dir, SYS=self.sys))
        self.enterContext(patch.object(wake.time, "sleep"))
        self.enterContext(patch.object(os, "write", side_effect=self.sysfs_write))

    def sysfs_write(self, fd, data):
        self.assertTrue(os.path.samestat(os.fstat(fd), self.control.stat()))
        self.assertTrue(self.marker.is_file())
        self.writes.append(data)
        os.ftruncate(fd, 0)  # sysfs attributes replace the old value
        return self.real_write(fd, data)

    def prepare(self):
        wake.run(["prepare", "false"])

    def restore(self):
        wake.run(["restore"])

    def test_both_policies(self):
        wake.run(["prepare", "true"])
        self.restore()
        self.assertEqual(self.writes, [])
        self.prepare()
        self.assertEqual(self.control.read_bytes(), wake.OFF)
        self.restore()
        self.restore()
        self.assertEqual(self.control.read_bytes(), wake.ON)
        self.assertEqual(self.writes, [wake.OFF, wake.ON])
        self.assertFalse(self.marker.exists())

    def test_foreign_disable(self):
        self.control.write_bytes(wake.OFF)
        self.prepare()
        self.restore()
        wake.run(["prepare", "true"])
        self.assertFalse(self.marker.exists())
        self.assertEqual(self.writes, [])

    def test_identity(self):
        for name in wake.IDS:
            with self.subTest(attribute=name):
                path = self.parent / name
                data = path.read_bytes()
                path.write_bytes(b"0x0000\n")
                with self.assertRaises(ValueError):
                    self.prepare()
                path.write_bytes(data)
        second = self.parent / "mhi4"
        second.mkdir()
        with self.assertRaises(ValueError):
            self.prepare()
        second.rmdir()
        self.control.unlink()
        self.control.symlink_to(self.wifi / "power/wakeup")
        with self.assertRaises(ValueError):
            self.prepare()
        self.assertEqual(self.writes, [])

    def test_bad_state(self):
        self.control.write_bytes(b"")
        with self.assertRaises(ValueError):
            self.prepare()
        self.assertFalse(self.marker.exists())
        self.assertEqual(self.writes, [])

    def test_stale_prepare(self):
        self.prepare()
        with self.assertRaises(ValueError):
            self.prepare()
        self.assertFalse(self.marker.exists())
        self.assertEqual(self.writes, [wake.OFF, wake.ON])

    def test_rebind(self):
        self.prepare()
        self.control.rename(self.control.with_suffix(".old"))
        self.control.write_bytes(wake.OFF)
        with self.assertRaises(ValueError):
            self.restore()
        self.assertTrue(self.marker.is_file())
        self.assertEqual(self.writes, [wake.OFF])

    def test_marker_before_disable(self):
        wake.mark(self.marker, wake.controller()[1])
        self.restore()
        self.assertFalse(self.marker.exists())
        self.assertEqual(self.writes, [])

    def test_lost_disable_reply(self):
        def short(fd, data):
            n = self.sysfs_write(fd, data)
            return n - int(data == wake.OFF)

        with patch.object(os, "write", side_effect=short), self.assertRaises(
            ValueError
        ):
            self.prepare()
        self.assertFalse(self.marker.exists())
        self.assertEqual(self.writes, [wake.OFF, wake.ON])

    def test_failed_registration(self):
        self.prepare()
        with patch.object(os, "write", return_value=len(wake.ON)) as write:
            with self.assertRaises(ValueError):
                self.restore()
            self.assertEqual(write.call_count, 3)
        self.assertTrue(self.marker.is_file())
        self.restore()
        self.assertEqual(self.writes, [wake.OFF, wake.ON])

    def test_directory_and_marker(self):
        self.run_dir.chmod(0o755)
        with self.assertRaises(ValueError):
            self.prepare()
        self.run_dir.chmod(0o700)
        self.marker.symlink_to(self.control)
        with self.assertRaises(ValueError):
            self.prepare()
        self.assertEqual(self.writes, [])

    def test_controller_redirect(self):
        for target in (
            self.parent / "driver",
            self.modem / "subsystem",
            self.sys / "bus/mhi/devices" / self.modem.name,
            self.sys / "bus/pci/devices" / wake.PCI,
        ):
            with self.subTest(target=target):
                original = target.readlink()
                target.unlink()
                target.symlink_to(self.wifi)
                with self.assertRaises(ValueError):
                    self.prepare()
                target.unlink()
                target.symlink_to(original)
        self.assertFalse(self.marker.exists())
        self.assertEqual(self.writes, [])

    def test_change_before_disable(self):
        original = wake.change

        def competing_disable(*args):
            self.control.write_bytes(wake.OFF)
            original(*args)

        with patch.object(
            wake, "change", side_effect=competing_disable
        ), self.assertRaises(ValueError):
            self.prepare()
        self.assertEqual(self.writes, [])
        self.assertFalse(self.marker.exists())
        self.assertEqual(self.control.read_bytes(), wake.OFF)

    def test_lost_restore_reply(self):
        self.prepare()

        def lost(fd, data):
            self.sysfs_write(fd, data)
            raise OSError("interrupted after write")

        with patch.object(os, "write", side_effect=lost):
            self.restore()
        self.assertFalse(self.marker.exists())
        self.assertEqual(self.writes, [wake.OFF, wake.ON])

    def test_policy_on_after_interrupted_disable(self):
        self.prepare()
        wake.run(["prepare", "true"])
        self.assertEqual(self.writes, [wake.OFF, wake.ON])
        self.assertFalse(self.marker.exists())

    def test_unconfirmed_disable(self):
        with patch.object(os, "write", return_value=len(wake.OFF)), self.assertRaises(
            ValueError
        ):
            self.prepare()
        self.assertFalse(self.marker.exists())
        self.assertEqual(self.control.read_bytes(), wake.ON)

    @unittest.skipIf(os.geteuid() == 0, "requires unprivileged caller")
    def test_no_unprivileged_cli(self):
        result = subprocess.run(
            [sys.executable, "-IBS", wake.__file__, "prepare", "true"],
            capture_output=True,
            check=False,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"requires root", result.stderr)

    def test_invalid_arguments(self):
        for args in ([], ["prepare"], ["prepare", "0"], ["restore", "false"]):
            with self.assertRaises(ValueError):
                wake.run(args)
        self.assertEqual(self.writes, [])


if __name__ == "__main__":
    unittest.main()
