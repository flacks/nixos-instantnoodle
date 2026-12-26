import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import monitor


class Power(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.partner = self.root / "typec/port0-partner"
        self.partner.mkdir(parents=True)
        self.role = self.root / "typec/port0/power_role"
        self.role.parent.mkdir()
        self.role.write_text("source [sink]\n")
        self.battery = self.root / "power_supply/bq27411-0"
        self.battery.mkdir(parents=True)
        (self.battery / "capacity").write_text("80")
        (self.battery / "charge_control_end_threshold").write_text("80")
        (self.battery / "current_now").write_text("-210000")
        self.online = self.root / "power_supply/pm8150b-charger/online"
        self.online.parent.mkdir()
        self.online.write_text("0")

    def test_sink_independent_of_pmic_online(self):
        self.assertEqual(monitor.sample(self.root), (-210000, 0))
        self.online.write_text("1")
        self.assertEqual(monitor.sample(self.root), (-210000, 1))

    def test_host_and_detach_ignored(self):
        self.role.write_text("[source] sink")
        self.assertIsNone(monitor.sample(self.root))
        self.role.write_text("source [sink]")
        self.partner.rmdir()
        self.assertIsNone(monitor.sample(self.root))

    def test_new_lower_target(self):
        (self.battery / "capacity").write_text("81")
        self.assertIsNone(monitor.sample(self.root))

    def test_invalid_charge(self):
        for value in ["", "-1", "101"]:
            (self.battery / "capacity").write_text(value)
            with self.assertRaises(ValueError):
                monitor.sample(self.root)


class Drain(unittest.TestCase):
    def setUp(self):
        self.now = 0
        self.window = monitor.Window()

    def feed(self, currents):
        for current in currents:
            self.now += 60
            yield self.window.update(
                self.now, (current * 1000, 0) if current is not None else None
            )

    def test_discharge_recovery_and_rearm(self):
        self.assertEqual(list(self.feed([-211] * 7)), [False] * 5 + [True, True])
        self.assertEqual(list(self.feed([10, 5, -70, 0, -11, 30])), [True] * 5 + [False])
        self.assertEqual(list(self.feed([-58] * 6)), [False] * 5 + [True])
        self.assertFalse(any(self.feed([None] + [-70] * 5)))

    def test_weak_port_with_one_good_minute(self):
        self.assertEqual(list(self.feed([-100, 97, -100, -100, -100, -100])), [False] * 5 + [True])

    def test_hold_charging_and_transients(self):
        self.assertFalse(any(self.feed([243, 1968, -600, 0, 11, -8, 0] + [-11] * 10)))
        self.assertFalse(any(self.feed([-60, -60, -60, -60, -60, 300])))
        self.assertFalse(any(self.feed([-900, 0, 0, 0, 0, -90])))

    def test_no_stale_samples(self):
        for gap in [300, -60]:
            self.setUp()
            self.assertFalse(any(self.feed([-100] * 5)))
            self.now += gap
            self.assertFalse(any(self.feed([-100] * 5)))

    def test_drop_if_recovering_now(self):
        self.assertFalse(any(self.feed([-200] * 5 + [0])))


class Alerts(unittest.TestCase):
    prefix = "qcom-smbx-charger c440000.spmi:pmic@2:charger@1000: battery safety "

    @patch("monitor.run")
    def test_recent_cutoff(self, run):
        run.return_value = self.prefix + "cutoff: stage=battery audit reason=-75 control-result=0"
        self.assertIn("voltage limit", monitor.explanation(0))
        self.assertIn("-b", run.call_args.args)
        self.assertIn("-n1", run.call_args.args)
        run.return_value = run.return_value.replace("-75", "-27")
        self.assertIn("current limit", monitor.explanation(0))
        run.return_value = run.return_value.replace("result=0", "result=-5")
        self.assertIn("input is off", monitor.explanation(0))
        run.return_value = self.prefix + "recovered; charge thresholds still apply"
        self.assertIn("input is off", monitor.explanation(0))

    @patch("monitor.run", side_effect=subprocess.CalledProcessError(1, "journalctl"))
    def test_no_journal(self, run):
        self.assertIn("keeping up", monitor.explanation(1))
        run.assert_not_called()
        self.assertIn("input is off", monitor.explanation(0))

    @patch("monitor.run", side_effect=['s ":1.55"', "u 320", ""])
    def test_closes_only_on_original_daemon(self, run):
        notice = monitor.notify("test", "test message")
        self.assertEqual(notice, (":1.55", "320"))
        self.assertIn("Notify", run.call_args.args)
        self.assertEqual(run.call_args.args[-1], "0")
        monitor.close(*notice)
        self.assertIn(":1.55", run.call_args.args)
        self.assertEqual(run.call_args.args[-3:], ("CloseNotification", "u", "320"))


class Service(unittest.TestCase):
    @patch("monitor.close")
    @patch("monitor.notify")
    @patch("monitor.sample")
    @patch("monitor.time.clock_gettime")
    @patch("monitor.time.sleep", return_value=None)
    def test_one_alert_per_episode_and_retry(self, sleep, clock, sample, notify, close):
        # Sample on a weak source, recover for three readings, then lose power again.
        drain = (-100000, 1)
        sample.side_effect = [drain] * 12 + [(0, 1)] * 3 + [drain] * 7 + [None]
        clock.side_effect = range(0, 23 * 60, 60)
        notify.side_effect = [
            subprocess.TimeoutExpired("busctl", 3),
            (":1.23", "11"),
            (":1.23", "12"),
        ]
        with self.assertRaises(StopIteration), patch("builtins.print"):
            monitor.main()
        self.assertEqual(notify.call_count, 3)
        self.assertEqual(close.call_args_list, [((":1.23", "11"), {}), ((":1.23", "12"), {})])
        self.assertEqual(sleep.call_count, 23)

    @patch("monitor.notify")
    @patch("monitor.sample")
    @patch("monitor.time.clock_gettime")
    @patch("monitor.time.sleep", return_value=None)
    def test_read_failure_breaks_window(self, sleep, clock, sample, notify):
        drain = (-211000, 0)
        sample.side_effect = [drain] * 5 + [OSError()] + [drain] * 5
        clock.side_effect = range(0, 10 * 60, 60)
        with self.assertRaises(StopIteration):
            monitor.main()
        notify.assert_not_called()
        self.assertEqual(sleep.call_count, 11)


if __name__ == "__main__":
    unittest.main()
