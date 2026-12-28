"""Exercise the GPIO and pinmux filter on synthetic Linux 7.3.7 records."""

import subprocess
import tempfile
import unittest
from pathlib import Path

READER = Path(__file__).with_name("pins.awk")
PINS = (7, 83, 110, 111)
OWNER = "Pinmux settings per pin\n" + "".join(
    f"pin {pin} (GPIO_{pin}): UNCLAIMED\n" for pin in PINS
)
HEADER = "gpiochip4: 181 GPIOs, parent: platform/f100000.pinctrl, f100000.pinctrl:\n"
OTHER = (
    "gpiochip2: 10 GPIOs, parent: platform/other, other:\n gpio7 : out high private\n"
)
SAMPLE = """ gpio7   : in  low  func0 2mA pull down
 gpio83  : in  high func0 2mA pull up
 gpio110 : in  low  func0 2mA pull down
 gpio111 : in  low  func0 2mA pull down
"""
EXPECTED = "".join(" ".join(line.split()) + "\n" for line in SAMPLE.splitlines())


class Pins(unittest.TestCase):
    def check(
        self, *, before=OWNER, sample=HEADER + SAMPLE, after=OWNER, expected=None
    ):
        with tempfile.TemporaryDirectory() as tmp:
            paths = []
            for i, data in enumerate((before, sample, after)):
                path = Path(tmp) / str(i)
                path.write_text(data)
                paths.append(path)
            result = subprocess.run(
                ["gawk", "-f", READER, *paths],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(result.returncode, 0 if expected else 1, result.stderr)
            self.assertEqual(result.stdout, expected or "")

    def test_scope(self):
        self.check(
            sample=OTHER + HEADER + " gpio8 : private\n" + SAMPLE + OTHER,
            expected=EXPECTED,
        )
        self.check(sample=HEADER.replace("chip4", "chip13") + SAMPLE, expected=EXPECTED)
        self.check(sample=HEADER.replace("f100000", "f1000000") + SAMPLE)
        self.check(sample=HEADER + SAMPLE + HEADER)
        self.check(sample=OTHER + SAMPLE)

    def test_unexpected_state_is_preserved(self):
        # A changed pull, output or mux must be visible to the comparison.
        old = "in  high func0 2mA pull up"
        new = "out low func3 16mA no pull"
        self.check(
            sample=HEADER + SAMPLE.replace(old, new),
            expected=EXPECTED.replace(" ".join(old.split()), new),
        )

    def test_ownership(self):
        for name in ("before", "after"):
            for bad in (
                "",
                OWNER + OWNER,
                OWNER.replace("UNCLAIMED", "claimed", 1),
                OWNER.replace("GPIO_83", "GPIO_7"),
                OWNER.replace("pin 111", "pin 112"),
            ):
                with self.subTest(name=name):
                    self.check(**{name: bad})

    def test_incomplete_or_ambiguous(self):
        for bad in (
            "",
            SAMPLE + SAMPLE,
            SAMPLE.replace("gpio83", "gpio8"),
            SAMPLE.replace("in  high", "egpio"),
            SAMPLE.replace("2mA", "3mA"),
            SAMPLE.replace("low", "low private"),
            SAMPLE.replace("func0", "func8"),
            SAMPLE.replace("pull up", "pull up extra"),
        ):
            with self.subTest(bad=bad):
                self.check(sample=HEADER + bad)


if __name__ == "__main__":
    unittest.main()
