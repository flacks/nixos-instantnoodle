# SPDX-License-Identifier: MIT
"""Validate complete slider polls on the OnePlus 8 Linux 7.3.7 GENI path."""

import json
import re
import sys

from check_window import READ, check

EVENT = re.compile(r"(\d+)\.(\d{6}): (i2c_read|geni_i2c_bus_setup|i2c_result): (.*)")
SETUP = "984000.i2c: clk_freq=100000 clk_div=7 t_high=10 t_low=12 t_cycle=26"


def analyze_adapter(lines):
    # A successful GPI transfer on this driver would produce an additional
    # setup event. Require complete, lossless triples and exclude retries.
    lines = iter(lines)
    check(
        re.fullmatch(r"# drop counters [1-9]\d* total 0", next(lines, "").strip()),
        "Missing or nonzero trace loss counters",
    )
    last = first = n = 0
    spans = []
    for line in lines:
        match = EVENT.fullmatch(line.strip())
        check(match, "Unexpected event in adapter trace")
        seconds, micros, event, body = match.groups()
        now = int(seconds) * 1_000_000 + int(micros)
        check(now >= last, "Events out of order")
        last = now
        step = n % 6
        if step in (0, 3):
            read = READ.fullmatch(body)
            check(
                event == "i2c_read"
                and read
                and read[1] == ("018" if step == 0 else "019"),
                "Unexpected slider read",
            )
            if step == 0:
                first = now
        elif step in (1, 4):
            check(
                event == "geni_i2c_bus_setup" and body == SETUP, "Unexpected GENI setup"
            )
        else:
            check(
                event == "i2c_result" and body == "i2c-1 n=2 ret=2",
                "Missing or unsuccessful transfer",
            )
            if step == 5:
                spans.append(now - first)
        n += 1
    check(n % 6 == 0 and len(spans) >= 2, "Need two or more complete slider pairs")
    return {
        "slider_pairs": len(spans),
        "min_pair_us": min(spans),
        "max_pair_us": max(spans),
    }


if __name__ == "__main__":
    try:
        print(json.dumps(analyze_adapter(sys.stdin)))
    except ValueError as error:
        sys.exit(str(error))
