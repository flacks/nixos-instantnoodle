"""Run the temporary Linux diagnostic against simulated SM8250 resources."""

import os
import shlex
import subprocess
import tempfile
import unittest
from pathlib import Path

from decode import PINS, decode, fields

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
