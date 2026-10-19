"""Exercise the RC2 backend, including incomplete child and policy failures."""

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import boot


class Rc2Tests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir="/dev/shm")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.bus = self.root / "devices"
        self.bus.mkdir()
        self.pci = self.bus / "0002:01:00.0"
        self.bridge = self.bus / "0002:00:00.0"
        self.bridge.mkdir()
        self.pci.mkdir()
        self.autoprobe = self.root / "drivers_autoprobe"
        self.autoprobe.write_text("1\n")
        self.events = []
        self.device = boot.Rc2Device.__new__(boot.Rc2Device)
        self.device.lock_fd = 99
        self.device.controller = self.pci / "mhi0"
        self.device.old_transport = 1
        self.device.transport_fd = None
        self.joined = True

    def run_reset(self, fault=None):
        def command(argv, timeout, capture=False, pass_fds=()):
            if argv[0] == "journalctl":
                count = self.events.count("unbind")
                return 0, "\n".join(
                    "mhi-pci-generic 0002:01:00.0: Embedded shutdown PCI state=D3hot result="
                    + ("-5" if fault == "d3hot" else "0")
                    for _ in range(count)
                )
            action = argv[-2] if "--rc2-child" in argv else argv[1]
            self.events.append(action)
            if action == fault:
                raise boot.BootFailure(action)
            if fault == "bind-unjoined" and action == "bind":
                self.joined = False
                raise boot.UnjoinedChildError("late enumeration")
            if action == "unbind":
                self.pci.rmdir()
                self.bridge.rmdir()
            if action == "bind":
                self.pci.mkdir()
                self.bridge.mkdir()
                (self.pci / "reset_method").write_text("bus\n")
            return 0, None

        def guarded(bound):
            self.events.append("bound" if bound else "removed")
            self.assertEqual(self.pci.exists(), bound)

        def write(path, value):
            if fault == "reset-policy" and path.name == "reset_method":
                raise boot.BootFailure("reset policy")
            path.write_bytes(value)
            self.events.append(
                "autoprobe " + value.decode().strip()
                if path == self.autoprobe
                else "reset disabled"
            )

        with (
            patch.object(boot, "PCI", self.pci),
            patch.object(boot, "AUTOPROBE", self.autoprobe),
            patch.object(boot, "PCI_DEVICES", self.bus),
            patch.object(boot, "command", side_effect=command),
            patch.object(boot, "write_sysfs", side_effect=write),
            patch.object(
                boot.time,
                "sleep",
                side_effect=lambda seconds: self.events.append("sleep " + str(seconds)),
            ),
            patch.object(self.device, "recovery_guard", side_effect=guarded),
        ):
            self.device.reset()

    def test_ordered_fixed_sequence_and_reset_disabled_before_probe(self):
        self.run_reset()
        self.assertLess(self.events.index("unbind"), self.events.index("sleep 3.2"))
        self.assertLess(
            self.events.index("sleep 3.2"), self.events.index("power-cycle")
        )
        self.assertLess(self.events.index("power-cycle"), self.events.index("bind"))
        self.assertLess(self.events.index("autoprobe 0"), self.events.index("bind"))
        self.assertLess(self.events.index("reset disabled"), self.events.index("probe"))
        self.assertEqual(self.autoprobe.read_text().strip(), "1")

    def test_first_reset_accepts_journal_without_prior_shutdown_records(self):
        # journalctl -g returns 1 when the first teardown has not happened yet.
        # Read the current kernel journal and filter locally so an ordinary
        # empty history does not prevent the first admitted recovery.
        def journal(argv, timeout, capture=False, pass_fds=()):
            return (1, "") if "-g" in argv else (0, "Linux version fixture")

        with patch.object(boot, "command", side_effect=journal):
            self.assertEqual(self.device.shutdown_records(), [])

    def test_failed_steps_never_admit_later_hardware_effects(self):
        for fault, forbidden in (
            ("d3hot", "power-cycle"),
            ("unbind", "power-cycle"),
            ("power-cycle", "bind"),
            ("bind", "probe"),
            ("reset-policy", "probe"),
        ):
            with self.subTest(fault=fault):
                self.setUp()
                with self.assertRaises(boot.BootFailure):
                    self.run_reset(fault)
                self.assertNotIn(forbidden, self.events)

    def test_unjoined_enumeration_keeps_autoprobe_closed(self):
        with self.assertRaises(boot.UnjoinedChildError):
            self.run_reset("bind-unjoined")
        self.assertEqual(self.autoprobe.read_text().strip(), "0")
        self.assertNotIn("probe", self.events)

    def test_incomplete_reset_policy_keeps_endpoint_unattached(self):
        with self.assertRaises(boot.BootFailure):
            self.run_reset("reset-policy")
        self.assertEqual(self.autoprobe.read_text().strip(), "0")
        self.assertNotIn("probe", self.events)

    def test_joined_failed_bind_without_endpoint_restores_autoprobe(self):
        with self.assertRaises(boot.BootFailure):
            self.run_reset("bind")
        self.assertEqual(self.autoprobe.read_text().strip(), "1")

    def test_manual_off_blocks_before_other_observations(self):
        with (
            patch.object(boot, "desired_enabled", return_value=False),
            self.assertRaises(boot.BootFailure),
        ):
            boot.rc2_policy_guard()


if __name__ == "__main__":
    unittest.main()
