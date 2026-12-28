# SPDX-License-Identifier: MIT
"""Synthetic filtered traces, with no I2C payloads."""

import unittest

from check_window import analyze


def event(t, text):
    return f" worker-123 [000] ..... 1.{t:06d}: {text}\n"


def pair(t):
    return [
        event(t, "i2c_read: i2c-1 #1 a=018 f=0001 l=3"),
        event(t + 1, "i2c_result: i2c-1 n=2 ret=2"),
        event(t + 2, "i2c_read: i2c-1 #1 a=019 f=0001 l=3"),
        event(t + 3, "i2c_result: i2c-1 n=2 ret=2"),
    ]


def vote(t, value):
    message = "0x10108" if value == "0x1" else "0x10008"
    return [
        event(
            t,
            "rpmh_send_msg: apps_rsc: tcs(m): 3 [active] cmd(n): 0 "
            f"msgid: {message} addr: 0x42904 data: {value} complete: 0",
        ),
        event(
            t + 100,
            f"rpmh_tx_done: apps_rsc: ack: tcs-m: 3 addr: 0x42904 data: {value}",
        ),
    ]


ON = vote(100_000, "0x1")
OFF = vote(600_000, "0")
GOOD = pair(10) + ON + pair(300_000) + OFF + pair(610_000)


class WindowTest(unittest.TestCase):
    def test_success(self):
        result = analyze(GOOD)
        self.assertEqual(result["slider_pairs"], [1, 1, 1])
        self.assertEqual(result["request_gap_us"], 500_000)
        self.assertEqual(analyze([line.split("..... ")[1] for line in GOOD]), result)
        self.assertEqual(result["on_completion_us"], 100)
        self.assertEqual(result["off_completion_us"], 100)
        self.assertEqual(analyze(pair(0)[2:] + GOOD + pair(700_000)[:1]), result)

    def test_need_all_phases(self):
        for start in (0, 6, 12):
            with self.assertRaises(ValueError):
                analyze(GOOD[:start] + GOOD[start + 4 :])
        for start in (100_050, 100_100, 599_998):
            with self.assertRaises(ValueError):
                analyze(GOOD[:6] + pair(start) + GOOD[10:])

    def test_partial_at_start_only(self):
        first = pair(0)
        self.assertEqual(analyze(first[1:] + GOOD), analyze(GOOD))
        for prefix in (first[1:2] * 2, first[2:] + pair(4)[2:], first + pair(4)[3:]):
            with self.assertRaises(ValueError):
                analyze(prefix + GOOD)

    def test_faults(self):
        for index in range(4, 12):
            with self.subTest(index=index), self.assertRaises(ValueError):
                analyze(GOOD[:index] + GOOD[index + 1 :])
        for key, replacement in (
            ("ret=2", "ret=-11"),
            ("018", "028"),
            ("019", "018"),
            ("tcs-m: 3", "tcs-m: 4"),
            ("0x42904", "0x42900"),
            ("[active]", "[wake]"),
            ("0x1 ", "0x0 "),
            ("1.600000", "1.400000"),
            ("1.600000", "1.700000"),
        ):
            with self.subTest(key=key), self.assertRaises(ValueError):
                analyze([line.replace(key, replacement) for line in GOOD])
        with self.assertRaises(ValueError):
            analyze(GOOD + vote(800_000, "0"))


if __name__ == "__main__":
    unittest.main()
