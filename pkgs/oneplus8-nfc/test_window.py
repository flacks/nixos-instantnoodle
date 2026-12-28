# SPDX-License-Identifier: MIT
"""Synthetic filtered traces, with no I2C payloads."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from check_adapter import analyze_adapter
from check_window import analyze

HEADER = "# drop counters 24 total 0"


def stamp(t):
    seconds, micros = divmod(t, 1_000_000)
    return f"{seconds + 1}.{micros:06d}"


def event(t, text):
    return f" worker-123 [000] ..... {stamp(t)}: {text}\n"


def pair(t, span=3):
    return [
        event(t, "i2c_read: i2c-1 #1 a=018 f=0001 l=3"),
        event(t + 1, "i2c_result: i2c-1 n=2 ret=2"),
        event(t + 2, "i2c_read: i2c-1 #1 a=019 f=0001 l=3"),
        event(t + span, "i2c_result: i2c-1 n=2 ret=2"),
    ]


def adapter_pair(t, span=1410):
    events = []
    for addr, start, end in (("018", t, t + 700), ("019", t + 710, t + span)):
        events.extend(
            [
                f"{stamp(start)}: i2c_read: i2c-1 #1 a={addr} f=0001 l=3",
                (
                    f"{stamp(start + 20)}: geni_i2c_bus_setup: 984000.i2c: "
                    "clk_freq=100000 clk_div=7 t_high=10 t_low=12 t_cycle=26"
                ),
                f"{stamp(end)}: i2c_result: i2c-1 n=2 ret=2",
            ]
        )
    return events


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
GOOD = pair(10) + ON + pair(300_000) + OFF + pair(610_000) + pair(810_000)


def window(events):
    return analyze([HEADER, *events])


class TraceTest(unittest.TestCase):
    def test_loss_counters(self):
        for reader, events in (
            (analyze, GOOD),
            (analyze_adapter, adapter_pair(10) + adapter_pair(200_000)),
        ):
            expected = reader([HEADER, *events])
            self.assertEqual(
                reader([HEADER, "# tracer: nop", "", "#", *events]), expected
            )
            for bad in (
                [],
                ["# drop counters 0 total 0"],
                ["# drop counters 24 total 1"],
                ["# drop counters 24 total 0 extra"],
                ["# tracer: nop", HEADER],
            ):
                with (
                    self.subTest(reader=reader, header=bad),
                    self.assertRaises(ValueError),
                ):
                    reader([*bad, *events])
            for extra in (HEADER, "# drop counters 24 total 1", "  # drop counters"):
                with (
                    self.subTest(reader=reader, extra=extra),
                    self.assertRaises(ValueError),
                ):
                    reader([HEADER, *events, extra])

    def test_review_limits(self):
        for reader, prefix, make_pair in (
            (window, GOOD[:-4], pair),
            (analyze_adapter, [HEADER, *adapter_pair(610_000)], adapter_pair),
        ):
            for span, gap in ((99_999, 399_999), (100_000, 200_000), (2000, 400_000)):
                with self.subTest(reader=reader, span=span, gap=gap):
                    events = prefix + make_pair(610_000 + gap, span)
                    if span == 99_999:
                        result = reader(events)
                        self.assertEqual(result["max_pair_us"], span)
                        self.assertEqual(result["max_start_gap_us"], gap)
                    else:
                        with self.assertRaises(ValueError):
                            reader(events)


class AdapterTest(unittest.TestCase):
    def setUp(self):
        self.trace = [HEADER]
        for n in range(1, 5):
            self.trace.extend(adapter_pair(100_000 * n))

    def test_adapter_trace(self):
        self.assertEqual(
            analyze_adapter(self.trace),
            {
                "slider_pairs": 4,
                "min_pair_us": 1410,
                "max_pair_us": 1410,
                "min_start_gap_us": 100_000,
                "max_start_gap_us": 100_000,
            },
        )

    def test_missing_or_extra_event(self):
        for i in range(len(self.trace)):
            with self.subTest(index=i):
                with self.assertRaises(ValueError):
                    analyze_adapter(self.trace[:i] + self.trace[i + 1 :])
                with self.assertRaises(ValueError):
                    analyze_adapter(self.trace[: i + 1] + self.trace[i:])
        with self.assertRaises(ValueError):
            analyze_adapter(self.trace[:7])

    def test_mismatched_setup_or_unreliable_trace(self):
        for key, repl in (
            ("total 0", "total 1"),
            ("24 total", "0 total"),
            ("984000", "980000"),
            ("clk_freq=100000", "clk_freq=400000"),
            ("clk_div=7", "clk_div=12"),
            ("018", "019"),
            ("ret=2", "ret=-5"),
            ("1.100700", "1.100001"),
        ):
            with self.subTest(key=key), self.assertRaises(ValueError):
                analyze_adapter([line.replace(key, repl) for line in self.trace])


def capture(ready=100, hold=100_000, done=100, on=0, off=1):
    def request(t, value, channel, latency):
        send, ack = vote(t, value)
        send = send.replace("0x10008", "0x10108").replace(
            "tcs(m): 3", f"tcs(m): {channel}"
        )
        ack = ack.replace("tcs-m: 3", f"tcs-m: {channel}")
        return [send, ack.replace(stamp(t + 100), stamp(t + latency))]

    return [
        HEADER,
        *request(0, "0x1", on, ready),
        *request(ready + hold, "0", off, done),
    ]


def measured():
    header, *events = capture()
    return [header, "# trace_clock mono", *events]


class SampleTest(unittest.TestCase):
    def setUp(self):
        self.samples = []
        for phase, active, start in (
            ("idle", 0, 990_000_000),
            ("requested", 1, 1_001_000_000),
            ("held", 1, 1_090_000_000),
            ("released", 0, 1_101_000_000),
            ("idle-again", 0, 1_150_000_000),
        ):
            self.samples.append(
                {
                    "phase": phase,
                    "enable": active,
                    "settled": active,
                    "users": 1 + active,
                    "l12a": {"software_enable": 1, "ready": 1, "follow_hwen": 128},
                    "start_ns": start,
                    "end_ns": start + 500_000,
                }
            )

    def test_samples(self):
        self.assertEqual(
            analyze(measured(), confirmed_off=True, samples=self.samples),
            analyze(measured(), confirmed_off=True),
        )
        with self.assertRaises(ValueError):
            analyze([HEADER, *GOOD], samples=self.samples)
        with self.assertRaises(ValueError):
            analyze([HEADER, *ON, *OFF], supply=True, samples=self.samples)
        for bad in (
            {},
            [],
            self.samples[:-1],
            self.samples + self.samples[:1],
            list(reversed(self.samples)),
            [None, *self.samples[1:]],
        ):
            with self.assertRaises(ValueError):
                analyze(measured(), confirmed_off=True, samples=bad)

    def test_clock(self):
        header, clock, *events = measured()
        for bad in (
            [header, *events],
            [header, "# trace_clock global", *events],
            [header, "# tracer: nop", clock, *events],
            [header, clock, *events, clock],
            [header, clock, *events, "# trace_clock global"],
            [header, clock, "# trace_clock: global", *events],
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                analyze(bad, confirmed_off=True, samples=self.samples)

    def test_sample_fields(self):
        for i, original in enumerate(self.samples):
            for k in original:
                bad = original.copy()
                del bad[k]
                self.reject(i, bad)
            for key in ("enable", "settled", "users"):
                for value in (
                    original[key] + 1,
                    float(original[key]),
                    bool(original[key]),
                ):
                    self.reject(i, original | {key: value})
            self.reject(i, original | {"phase": "unexpected"})
            self.reject(i, original | {"extra": 0})
            self.reject(i, original | {"l12a": None})
            for key in original["l12a"]:
                for value in (0, True, float(original["l12a"][key])):
                    self.reject(i, original | {"l12a": original["l12a"] | {key: value}})

    def reject(self, i, bad):
        samples = self.samples.copy()
        samples[i] = bad
        with self.subTest(i=i, sample=bad), self.assertRaises(ValueError):
            analyze(measured(), confirmed_off=True, samples=samples)

    def test_sample_times(self):
        first, requested, held, released, last = self.samples
        self.reject(0, first | {"start_ns": -1, "end_ns": 2})
        self.reject(0, first | {"start_ns": False, "end_ns": 2})
        self.reject(0, first | {"start_ns": 0, "end_ns": True})
        self.reject(0, first | {"end_ns": 990_000_001.0})
        self.reject(1, requested | {"start_ns": requested["end_ns"]})
        self.reject(1, requested | {"end_ns": requested["start_ns"] - 1})
        self.reject(
            2,
            held
            | {"start_ns": requested["end_ns"] - 1, "end_ns": requested["end_ns"] + 1},
        )
        self.reject(
            4, last | {"start_ns": released["end_ns"], "end_ns": released["end_ns"] + 1}
        )
        self.reject(4, last | {"end_ns": last["start_ns"] + 20_000_000})
        # These endpoints are still in the event's rounded ftrace tick.
        for i, key, edge, safe in (
            (0, "end_ns", 1_000_000_000 - 500, -1),
            (1, "start_ns", 1_000_100_000 + 499, 1),
            (2, "end_ns", 1_100_100_000 - 500, -1),
            (3, "start_ns", 1_100_200_000 + 499, 1),
        ):
            self.reject(i, self.samples[i] | {key: edge})
            self.samples[i][key] = edge + safe
        last["end_ns"] = last["start_ns"] + 19_999_999
        analyze(measured(), confirmed_off=True, samples=self.samples)

    def test_cli(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "samples.json"

            def run(text, *options):
                path.write_text(text)
                return subprocess.run(
                    [
                        sys.executable,
                        "-B",
                        str(Path(__file__).with_name("check_window.py")),
                        *options,
                        "--samples",
                        str(path),
                    ],
                    check=False,
                    input="\n".join(measured()),
                    text=True,
                    capture_output=True,
                )

            data = json.dumps(self.samples)
            good = run(data, "--confirmed-off")
            self.assertEqual(good.returncode, 0, good.stderr)
            self.assertEqual(
                json.loads(good.stdout), analyze(measured(), confirmed_off=True)
            )
            for result in (
                run(data),
                run(data, "--supply"),
                run("null", "--confirmed-off"),
                run("not JSON", "--confirmed-off"),
                run(
                    data.replace('"ready": 1', '"ready": 0, "ready": 1'),
                    "--confirmed-off",
                ),
            ):
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, "")
                self.assertNotIn("Traceback", result.stderr)


class WindowTest(unittest.TestCase):
    def test_success(self):
        result = window(GOOD)
        self.assertEqual(result["slider_pairs"], [1, 1, 2])
        self.assertEqual(result["min_pair_us"], 3)
        self.assertEqual(result["max_pair_us"], 3)
        self.assertEqual(result["min_start_gap_us"], 200_000)
        self.assertEqual(result["max_start_gap_us"], 310_000)
        self.assertEqual(result["request_gap_us"], 500_000)
        self.assertEqual(window([line.split("..... ")[1] for line in GOOD]), result)
        self.assertEqual(result["on_completion_us"], 100)
        self.assertEqual(result["off_completion_us"], 100)
        self.assertEqual(window(pair(0)[2:] + GOOD + pair(1_010_000)[:1]), result)

    def test_supply_trace(self):
        trace = [HEADER, *ON, *OFF]
        self.assertEqual(
            analyze(trace, supply=True),
            {
                "request_gap_us": 500000,
                "on_completion_us": 100,
                "off_completion_us": 100,
            },
        )
        for bad in (
            [HEADER, *GOOD],
            [HEADER, *ON, *vote(350_000, "0"), *OFF],
            [HEADER, *ON, OFF[0]],
            [HEADER, *ON, OFF[1], OFF[0]],
            [HEADER, *ON, *vote(350_000, "0")],
            *[
                [line.replace(old, new) for line in trace]
                for old, new in (
                    ("24 total", "21 total"),
                    ("total 0", "total 1"),
                    ("tcs-m: 3", "tcs-m: 1"),
                    ("0x42904", "0x42304"),
                    ("1.100100", "1.100000"),
                )
            ],
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                analyze(bad, supply=True)
        with self.assertRaises(ValueError):
            analyze(trace)

    def test_confirmed_off(self):
        valid = capture()
        self.assertEqual(
            analyze(valid, confirmed_off=True),
            {
                "request_gap_us": 100100,
                "on_completion_us": 100,
                "off_completion_us": 100,
            },
        )
        analyze(capture(19_999, 120_000, 19_999, 1, 1), confirmed_off=True)
        with self.assertRaises(ValueError):
            analyze(valid, supply=True)
        for bad in (
            [HEADER, *ON, *OFF],
            capture(ready=0),
            capture(done=0),
            capture(ready=20_000),
            capture(done=20_000),
            capture(hold=99_999),
            capture(hold=1_000_000),
            capture(on=2),
            capture(off=3),
            valid[:-1],
            [*valid, *pair(400_000)],
            [*valid, *valid[1:]],
            *[
                [line.replace(a, b) for line in valid]
                for a, b in (
                    ("24 total", "23 total"),
                    ("total 0", "total 1"),
                    ("tcs-m: 1", "tcs-m: 0"),
                    ("0x42904", "0x42304"),
                    ("0x10108", "0x10008"),
                )
            ],
            [*valid[:3], valid[3].replace("0x10108", "0x10008"), valid[4]],
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                analyze(bad, confirmed_off=True)
        with self.assertRaises(ValueError):
            analyze(valid, supply=True, confirmed_off=True)

    def test_request_headers(self):
        for old, new in (
            ("0x10108", "0x10008"),
            ("0x10008", "0x10108"),
            ("complete: 0", "complete: 1"),
            ("cmd(n): 0", "cmd(n): 1"),
        ):
            with self.subTest(old=old), self.assertRaises(ValueError):
                window([line.replace(old, new) for line in GOOD])

    def test_need_all_phases(self):
        for start in (0, 6, 12, 16):
            with self.assertRaises(ValueError):
                window(GOOD[:start] + GOOD[start + 4 :])
        for start in (100_050, 100_100, 599_998):
            with self.assertRaises(ValueError):
                window(GOOD[:6] + pair(start) + GOOD[10:])
        # A read spanning release cannot count as one of the two later pairs.
        crossing = pair(600_050, 60)
        with self.assertRaises(ValueError):
            window(GOOD[:11] + crossing[:3] + OFF[1:] + crossing[3:] + GOOD[-4:])
        with self.assertRaises(ValueError):
            window(GOOD[:-1])

    def test_partial_at_end(self):
        for tail in (
            pair(1_210_000)[:1],
            pair(1_010_000)[:1] + pair(1_110_000)[1:2],
            pair(1_010_000)[2:3],
            pair(1_010_000)[:2] + pair(1_010_010)[:1],
        ):
            with self.subTest(tail=tail), self.assertRaises(ValueError):
                window(GOOD + tail)

    def test_untimely_pair_across_release(self):
        # Exclude a straddling pair from the count, but still check its span.
        crossing = pair(510_000, 100_000)
        with self.assertRaises(ValueError):
            window(GOOD[:10] + crossing[:3] + OFF + crossing[3:] + GOOD[12:])

    def test_partial_at_start_only(self):
        first = pair(0)
        self.assertEqual(window(first[1:] + GOOD), window(GOOD))
        for prefix in (first[1:2] * 2, first[2:] + pair(4)[2:], first + pair(4)[3:]):
            with self.assertRaises(ValueError):
                window(prefix + GOOD)
        with self.assertRaises(ValueError):
            window(pair(-100_000, 100_003)[2:] + GOOD)

    def test_faults(self):
        for index in range(4, 12):
            with self.subTest(index=index), self.assertRaises(ValueError):
                window(GOOD[:index] + GOOD[index + 1 :])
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
                window([line.replace(key, replacement) for line in GOOD])
        with self.assertRaises(ValueError):
            window(GOOD + vote(900_000, "0"))


if __name__ == "__main__":
    unittest.main()
