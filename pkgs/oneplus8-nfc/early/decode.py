"""Decode the two filtered op8-nfc-v1 records from one Linux 7.3.7 boot."""

import argparse
import json
import re
from pathlib import Path

PINS = (7, 83, 110, 111)
PULL = ("none", "down", "keeper", "up")
PAIR = r"([0-9a-f]{8})/([0-9a-f]{8})"
RECORD = re.compile(
    r"op8-nfc-v1 (mapped|ready) try=([1-9][0-9]{0,9})"
    + "".join(f" {pin}={PAIR}" for pin in PINS)
)


def fields(ctl, io):
    # SM8250 PINGROUP has ten entries. A fourth selector bit is absent
    # from the Linux 7.3.7 debugfs presentation.
    mux = (ctl >> 2) & 15
    remote = bool(ctl & (1 << 11)) and not ctl & (1 << 12)
    output = bool(ctl & (1 << 9))
    return {
        "mux": mux,
        "drive_mA": 2 * (1 + ((ctl >> 6) & 7)),
        "pull": PULL[ctl & 3],
        "owner": "egpio" if remote else "tlmm",
        "direction": "out" if output else "in",
        "sample": io & 1,
        "latch": (io >> 1) & 1,
        # Neither an output latch nor a remote or alternate function
        # establishes a local GPIO input sample.
        "gpio_input": None if remote or mux or output else io & 1,
    }


def decode(text):
    lines = text.splitlines()
    if len(lines) != 2:
        raise ValueError("Expected exactly two records")
    result = {}
    for phase, line in zip(("mapped", "ready"), lines, strict=True):
        match = RECORD.fullmatch(line)
        if not match or match[1] != phase:
            raise ValueError(f"Malformed or misplaced {phase} record")
        attempt = int(match[2])
        if attempt > 0x7FFFFFFF or (phase == "mapped" and attempt != 1):
            raise ValueError("Unexpected probe attempt")
        result[phase] = {
            "attempt": attempt,
            "pins": {
                pin: fields(int(match[3 + 2 * i], 16), int(match[4 + 2 * i], 16))
                for i, pin in enumerate(PINS)
            },
        }
    return result


def read_records(path):
    with path.open("rb") as stream:
        data = stream.read(513)
    if len(data) > 512:
        raise ValueError("Expected only the filtered samples")
    return decode(data.decode("ascii"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("records", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(read_records(args.records), indent=2))
    except (ValueError, OSError) as error:
        parser.error(str(error))
