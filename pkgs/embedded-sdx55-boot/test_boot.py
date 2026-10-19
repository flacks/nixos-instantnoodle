"""Bounded boot recovery effects and deliberate Cellular Off behavior."""

import unittest

from boot import BootFailure, boot


class Device:
    def __init__(self, results=(0,), enabled=True):
        self.results = iter(results)
        self.enabled = enabled
        self.events = []
        self.attempted = False
        self.busy = False
        self.reset_error = False
        self.ready = True

    def transfer(self):
        self.events.append("transfer joined")
        return next(self.results)

    def guard(self):
        self.events.append("guard")
        if not self.enabled or self.busy:
            raise BootFailure("recovery not allowed")

    def admit_reset(self):
        self.events.append("admit")
        if self.attempted:
            raise BootFailure("attempt exhausted")
        self.attempted = True

    def reset(self):
        self.events.append("reset")
        if self.reset_error:
            raise BootFailure("reset failed")

    def wait_transport(self):
        self.events.append("fresh transport")

    def verify_mission(self):
        self.events.append("mission")
        if not self.ready:
            raise BootFailure("mission unavailable")


class RecoveryTests(unittest.TestCase):
    def test_normal_boot_has_no_reset(self):
        d = Device()
        boot(d)
        self.assertEqual(d.events, ["transfer joined", "mission"])

    def test_debug_recovery_joins_loader_and_records_before_reset(self):
        d = Device((75, 0))
        boot(d)
        self.assertEqual(
            d.events,
            [
                "transfer joined",
                "guard",
                "admit",
                "guard",
                "reset",
                "fresh transport",
                "guard",
                "transfer joined",
                "mission",
            ],
        )

    def test_other_loader_failures_do_not_reset(self):
        for status in (1, 2, -15, 124):
            with self.subTest(status=status):
                d = Device((status,))
                with self.assertRaises(BootFailure):
                    boot(d)
                self.assertEqual(d.events, ["transfer joined"])

    def test_off_never_resets(self):
        d = Device((75,), enabled=False)
        with self.assertRaises(BootFailure):
            boot(d)
        self.assertNotIn("admit", d.events)
        self.assertNotIn("reset", d.events)

    def test_busy_owner_never_resets(self):
        d = Device((75,))
        d.busy = True
        with self.assertRaises(BootFailure):
            boot(d)
        self.assertNotIn("reset", d.events)

    def test_off_racing_admission_wins(self):
        d = Device((75,))

        def admit():
            d.attempted = True
            d.enabled = False

        d.admit_reset = admit
        with self.assertRaises(BootFailure):
            boot(d)
        self.assertNotIn("reset", d.events)

    def test_repeated_debug_result_has_only_one_reset(self):
        d = Device((75, 75))
        with self.assertRaises(BootFailure):
            boot(d)
        self.assertEqual(d.events.count("reset"), 1)
        self.assertNotIn("mission", d.events)

    def test_service_restart_cannot_reset_twice(self):
        d = Device((75,))
        d.attempted = True
        with self.assertRaises(BootFailure):
            boot(d)
        self.assertNotIn("reset", d.events)

    def test_reset_error_does_not_retry_transfer(self):
        d = Device((75,))
        d.reset_error = True
        with self.assertRaises(BootFailure):
            boot(d)
        self.assertEqual(d.events.count("transfer joined"), 1)
        self.assertTrue(d.attempted)

    def test_transfer_success_requires_mission(self):
        d = Device()
        d.ready = False
        with self.assertRaises(BootFailure):
            boot(d)


if __name__ == "__main__":
    unittest.main()
