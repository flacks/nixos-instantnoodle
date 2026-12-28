# SPDX-License-Identifier: MIT
"""Compare an isolated DAL tlmm_sleep sequence with two saved Linux samples."""

import argparse
import json
import struct
from pathlib import Path

from decode import PINS, read_records

# SM8250 TLMM block, independent of the number of declared sleep settings.
PIN_COUNT = 180
MAX_BYTES = 4 * (1 + PIN_COUNT)
PULL = {0x04: "down", 0x08: "up", 0x10: "none", 0x20: "keeper"}


def sleep_settings(word):
    # GPIODevCfg.h encodes each field as flags. Require one choice per
    # field so an unfamiliar format cannot silently produce a default.
    direction = word & 3
    pull = word & 0x3C
    level = word & 0xC0
    if (
        word & ~0x1FF
        or direction not in (1, 2)
        or pull not in PULL
        or level not in (0x40, 0x80)
    ):
        raise ValueError("Unknown TLMM sleep setting")
    setting = {
        "direction": "in" if direction == 1 else "out",
        "pull": PULL[pull],
        "apply_if_free": bool(word & 0x100),
    }
    if direction == 2:
        setting["output"] = int(level == 0x80)
    return setting


def compare(data, samples):
    # The first little-endian word is the last index, not a byte length.
    if len(data) < 4 or len(data) > MAX_BYTES:
        raise ValueError("Expected only the SM8250 tlmm_sleep sequence")
    count = struct.unpack_from("<I", data)[0] + 1
    if len(data) != 4 * (1 + count):
        raise ValueError("Length disagrees with the declared TLMM pin count")
    settings = [
        sleep_settings(word) for word in struct.unpack_from(f"<{count}I", data, 4)
    ]
    pins = {}
    for pin in PINS:
        pins[pin] = {
            "sleep": settings[pin] if pin < count else None,
            "mapped": samples["mapped"]["pins"][pin],
            "ready": samples["ready"]["pins"][pin],
        }
    return {
        "declared_entries": count,
        "ready_attempt": samples["ready"]["attempt"],
        "pins": pins,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sequence", type=Path)
    parser.add_argument("records", type=Path)
    args = parser.parse_args()
    try:
        with args.sequence.open("rb") as stream:
            data = stream.read(MAX_BYTES + 1)
        print(json.dumps(compare(data, read_records(args.records)), indent=2))
    except (ValueError, OSError) as error:
        parser.error(str(error))
