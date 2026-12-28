# SPDX-License-Identifier: MIT
"""Offline last-user release on USB runtime suspend."""

import unittest

from check_usb_rail import analyze

SUSPEND = "rpm_suspend: a600000.usb flags-8 cnt-0  dep-0  auto-1 p-0 irq-0 child-0"
RESUME = "rpm_resume: a600000.usb flags-0 cnt-1  dep-0  auto-0 p-0 irq-0 child-0"
SEND = "rpmh_send_msg: apps_rsc: tcs(m): 1 [active] cmd(n): 0 msgid: {} addr: 0x42304 data: {} complete: 0"
DONE = "rpmh_tx_done: apps_rsc: ack: tcs-m: 1 addr: 0x42304 data: {}"


def fixture():
    lines = [
        "# drop counters 24 total 0",
        "# trace_clock mono",
        "1.000000: " + SUSPEND,
        "1.001000: regulator_disable: name=vreg_l12a_1p8",
        "1.001010: " + SEND.format("0x10008", "0x0"),
        "1.001020: regulator_disable_complete: name=vreg_l12a_1p8",
        "1.001030: " + DONE.format("0x0"),
        "2.000000: " + RESUME,
        "2.002000: regulator_enable: name=vreg_l12a_1p8",
        "2.002010: " + SEND.format("0x10108", "0x1"),
        "2.002030: " + DONE.format("0x1"),
        "2.002040: regulator_enable_complete: name=vreg_l12a_1p8",
    ]
    samples = []
    # Include two longer envelopes with sysfs reads outside the PMIC timing.
    for phase, active, ms in (
        ("before", 1, 900),
        ("suspended", 0, 1100),
        ("held", 0, 1800),
        ("resumed", 1, 2150),
        ("after", 1, 2500),
    ):
        samples.append(
            {
                "phase": phase,
                "start_ns": ms * 1_000_000,
                "end_ns": (ms + (21 if phase in ("held", "resumed") else 5))
                * 1_000_000,
                "runtime": "active" if active else "suspended",
                "regulator": "enabled" if active else "disabled",
                "usage": active,
                "users": active,
                "enable": 0,
                "settled": 0,
                "l12a": {"software_enable": active, "follow_hwen": 128, "ready": 1},
            }
        )
    return lines, samples


class RailTest(unittest.TestCase):
    def test_ready_is_an_observation(self):
        lines, rows = fixture()
        for first, second in ((0, 0), (1, 0), (1, 1), (0, 1)):
            rows[1]["l12a"]["ready"] = first
            rows[2]["l12a"]["ready"] = second
            result = analyze(lines, rows)
            self.assertEqual(result["suspended_ready"], [first, second])
            self.assertEqual(result["disable_tx_us"], 20)
            self.assertEqual(result["enable_tx_us"], 20)
            self.assertEqual(result["disable_complete_minus_tx_done_us"], -10)

    def test_async_off_and_repeated_autosuspend(self):
        lines, rows = fixture()
        lines[5], lines[6] = (
            lines[6].replace("1030:", "1020:"),
            lines[5].replace("1020:", "1030:"),
        )
        lines.insert(3, "1.000004: " + SUSPEND.replace("flags-8", "flags-a"))
        self.assertEqual(analyze(lines, rows)["disable_complete_minus_tx_done_us"], 10)
        rows[1]["start_ns"] = 1_001_030_499
        with self.assertRaises(ValueError):
            analyze(lines, rows)

    def test_async_suspend_requires_worker(self):
        lines, rows = fixture()
        lines[2] = lines[2].replace("flags-8", "flags-9")
        with self.assertRaises(ValueError):
            analyze(lines, rows)
        lines.insert(3, "1.000010: " + SUSPEND.replace("flags-8", "flags-a"))
        analyze(lines, rows)
        lines.insert(4, "1.000020: " + SUSPEND.replace("flags-8", "flags-9"))
        with self.assertRaises(ValueError):
            analyze(lines, rows)

    def test_trace_complete(self):
        lines, rows = fixture()
        for i in range(len(lines)):
            with self.subTest(i=i), self.assertRaises(ValueError):
                analyze(lines[:i] + lines[i + 1 :], rows)
        for i, old, new in (
            (0, "24", "21"),
            (0, "total 0", "total 1"),
            (1, "mono", "local"),
            (2, "cnt-0", "cnt-1"),
            (2, "auto-1", "auto-0"),
            (3, "l12a", "l14a"),
            (4, "0x10008", "0x10108"),
            (4, "0x42304", "0x42904"),
            (4, "[active]", "[sleep]"),
            (6, "tcs-m: 1", "tcs-m: 0"),
            (6, "0x0", "0x1"),
            (7, "a600000", "other"),
            (8, "2.002", "1.990"),
            (9, "0x10108", "0x10008"),
            (10, "2.002030", "2.002010"),
            (11, "2.002040", "2.002020"),
        ):
            with self.subTest(i=i, old=old), self.assertRaises(ValueError):
                analyze(lines[:i] + [lines[i].replace(old, new)] + lines[i + 1 :], rows)
        for extra in [
            lines[0],
            lines[1],
            lines[-1],
            lines[7],
            lines[6].replace("42304", "42904"),
        ]:
            with self.assertRaises(ValueError):
                analyze(lines[:7] + [extra] + lines[7:], rows)

    def test_state(self):
        for i, key, value in (
            (0, "enable", 1),
            (1, "settled", False),
            (2, "users", 1),
            (2, "usage", 1),
            (2, "runtime", "active"),
            (1, "regulator", "enabled"),
            (3, "users", 0),
            (3, "phase", "after"),
            (0, "extra", 1),
            (2, "l12a", None),
        ):
            lines, rows = fixture()
            rows[i][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                analyze(lines, rows)
        for key, value in (
            ("software_enable", 1),
            ("ready", True),
            ("ready", 2),
            ("follow_hwen", 0),
            ("extra", 0),
        ):
            lines, rows = fixture()
            rows[1]["l12a"][key] = value
            with self.assertRaises(ValueError):
                analyze(lines, rows)
        lines, rows = fixture()
        rows[4]["l12a"]["ready"] = 0
        with self.assertRaises(ValueError):
            analyze(lines, rows)

    def test_intervals(self):
        for i, key, ns in (
            (0, "end_ns", 999_999_500),
            (1, "start_ns", 1_001_030_499),
            (2, "start_ns", 1_104_000_000),
            (2, "end_ns", 1_999_999_500),
            (3, "start_ns", 2_002_040_499),
            (4, "end_ns", 2_500_000_000),
            (0, "start_ns", False),
        ):
            lines, rows = fixture()
            rows[i][key] = ns
            with self.subTest(i=i), self.assertRaises(ValueError):
                analyze(lines, rows)
        for rows in (None, fixture()[1][1:], fixture()[1] * 2):
            with self.assertRaises(ValueError):
                analyze(fixture()[0], rows)


if __name__ == "__main__":
    unittest.main()
