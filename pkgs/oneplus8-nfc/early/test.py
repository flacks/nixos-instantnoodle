"""Run the temporary Linux diagnostic against simulated SM8250 resources."""

import os
import shlex
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from decode import PINS, decode, fields
from handoff import compare, sleep_settings

SOURCE = Path(__file__).resolve().parent


def simulate():
    # The helper is the first contiguous insertion in the diagnostic patch.
    lines = (SOURCE / "sample.patch").read_text().splitlines()
    start = next(i for i, line in enumerate(lines) if line.startswith("+/* Temporary"))
    end = next(i for i in range(start, len(lines)) if not lines[i].startswith("+"))
    helper = "".join(line[1:] + "\n" for line in lines[start:end])
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        (tmp / "sample.inc").write_text(helper)
        exe = tmp / "simulate"
        subprocess.run(
            [
                *shlex.split(os.environ.get("CC", "cc")),
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-UNDEBUG",
                "-I" + directory,
                str(SOURCE / "sim.c"),
                "-o",
                exe,
            ],
            check=True,
        )
        return subprocess.check_output([exe], text=True)


class TestSamples(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = simulate()

    def test_first_attempt_survives_deferral(self):
        samples = decode(self.text)
        self.assertEqual(samples["mapped"]["attempt"], 1)
        self.assertEqual(samples["ready"]["attempt"], 2)
        pins = samples["mapped"]["pins"]
        self.assertEqual(pins, samples["ready"]["pins"])
        for pin in PINS:
            self.assertEqual(pins[pin]["gpio_input"], int(pin == 83))
            self.assertEqual(pins[pin]["pull"], "up" if pin == 83 else "down")

    def test_transition_preserved(self):
        text = self.text.replace("ready try=2", "ready try=1").replace(
            "83=00000003", "83=00000023", 1
        )
        samples = decode(text)
        self.assertEqual(samples["mapped"]["pins"][83]["mux"], 8)
        self.assertIsNone(samples["mapped"]["pins"][83]["gpio_input"])
        self.assertEqual(samples["ready"]["pins"][83]["gpio_input"], 1)

    def test_interpretation(self):
        for mux in range(16):
            pin = fields(mux << 2, 3)
            self.assertEqual(pin["mux"], mux)
            self.assertEqual(pin["gpio_input"], None if mux else 1)
        self.assertIsNone(fields(1 << 11, 1)["gpio_input"])
        self.assertEqual(fields(3 << 11, 1)["gpio_input"], 1)
        self.assertEqual(fields(0, 2)["gpio_input"], 0)
        output = fields(0x3C2, 2)
        self.assertIsNone(output["gpio_input"])
        self.assertEqual(output["latch"], 1)
        self.assertEqual(output["sample"], 0)
        self.assertEqual(output["pull"], "keeper")
        self.assertEqual(output["drive_mA"], 16)

    def test_short_table(self):
        table = struct.pack("<39I", 37, *([0x45] * 38))
        result = compare(table, decode(self.text))
        self.assertEqual(result["declared_entries"], 38)
        pins = result["pins"]
        self.assertEqual(
            pins[7]["sleep"],
            {
                "direction": "in",
                "pull": "down",
                "apply_if_free": False,
            },
        )
        self.assertEqual(pins[7]["ready"]["gpio_input"], 0)
        for pin in (83, 110, 111):
            self.assertIsNone(pins[pin]["sleep"])
        self.assertEqual(pins[83]["mapped"]["gpio_input"], 1)
        self.assertEqual(result["ready_attempt"], 2)

    def test_table_boundaries(self):
        for count in range(1, 181):
            table = struct.pack(f"<{count + 1}I", count - 1, *([0x45] * count))
            result = compare(table, decode(self.text))
            self.assertEqual(result["declared_entries"], count)
            for pin in PINS:
                self.assertEqual(result["pins"][pin]["sleep"] is not None, pin < count)

    def test_sleep_and_live_are_independent(self):
        words = [0x45] * 180
        words[7] = 0x18A
        words[83] = 0x152
        words[110] = 0x61
        words[111] = 0x51
        table = struct.pack("<181I", 179, *words)
        text = self.text.replace("83=00000003", "83=00000023", 1)
        pins = compare(table, decode(text))["pins"]
        self.assertEqual(
            pins[7]["sleep"],
            {
                "direction": "out",
                "pull": "up",
                "apply_if_free": True,
                "output": 1,
            },
        )
        self.assertEqual(pins[7]["mapped"]["direction"], "in")
        self.assertEqual(pins[83]["sleep"]["output"], 0)
        self.assertIsNone(pins[83]["mapped"]["gpio_input"])
        self.assertEqual(pins[83]["ready"]["gpio_input"], 1)
        self.assertEqual(pins[110]["sleep"]["pull"], "keeper")
        self.assertEqual(pins[111]["sleep"]["pull"], "none")

    def test_invalid_sequence(self):
        data = struct.pack("<39I", 37, *([0x45] * 38))
        for blob in (
            b"",
            data[:3],
            data[:-4],
            data[:-1],
            data + b"extra",
            data + bytes(4),
            struct.pack("<182I", 180, *([0x45] * 181)),
            struct.pack("<I", 0xFFFFFFFF),
        ):
            with self.subTest(length=len(blob)), self.assertRaises(ValueError):
                compare(blob, decode(self.text))
        for count in (1, 38, 180):
            # A bad declaration outside the four reported pins still
            # invalidates the table, including when no NFC pin is present.
            words = [0x45] * count
            words[0] = 0xFFFFFFFF
            invalid = struct.pack(f"<{count + 1}I", count - 1, *words)
            with self.subTest(count=count), self.assertRaises(ValueError):
                compare(invalid, decode(self.text))
        for flag in (0x44, 0x47, 0x41, 0x4D, 0x05, 0xC5, 0x245):
            with self.subTest(flag=flag), self.assertRaises(ValueError):
                sleep_settings(flag)

    def test_incomplete_or_ambiguous(self):
        a, b = self.text.splitlines(keepends=True)
        for text in (
            "",
            a,
            b,
            b + a,
            a + b + a,
            a + a,
            a + b + "extra",
            a.replace("try=1", "try=2") + b,
            a + b.replace("try=2", "try=0"),
            a + b.replace("try=2", "try=2147483648"),
            a + b.replace("83=", "7="),
            a.replace("00000001", "0000") + b,
        ):
            with self.subTest(text=text), self.assertRaises(ValueError):
                decode(text)


if __name__ == "__main__":
    unittest.main()
