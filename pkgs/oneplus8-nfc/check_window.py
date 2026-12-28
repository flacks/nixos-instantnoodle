# SPDX-License-Identifier: MIT
"""Check a stopped, filtered ftrace instance. Emit counts and times only."""

import json
import re
import sys

EVENT = re.compile(
    r"(?:^|\s)(\d+)\.(\d{6}): (rpmh_send_msg|rpmh_tx_done|i2c_read|i2c_result): (.*)"
)
SEND = re.compile(
    r"apps_rsc: tcs\(m\): (\d+) \[active\] cmd\(n\): \d+ msgid: 0x[0-9a-f]+ "
    r"addr: 0x42904 data: (0x1|0x0|0) complete: [01]"
)
ACK = re.compile(r"apps_rsc: ack: tcs-m: (\d+) addr: 0x42904 data: (0x1|0x0|0)")
READ = re.compile(r"i2c-1 #1 a=(018|019) f=0001 l=3")


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def analyze(lines):
    clocks = []
    pairs = []
    pending = down = None
    last = -1
    first_result = first_read = True
    for line in lines:
        if line.startswith("#") or not line.strip():
            continue
        m = EVENT.search(line)
        check(m, "Unexpected event in filtered trace")
        seconds, micros, event, body = m.groups()
        now = int(seconds) * 1_000_000 + int(micros)
        check(now >= last, "Events out of order")
        last = now
        if event in ("rpmh_send_msg", "rpmh_tx_done"):
            i = len(clocks)
            check(i < 4 and (event == "rpmh_send_msg") == (i % 2 == 0), "Clock order")
            msg = (ACK if i % 2 else SEND).fullmatch(body)
            check(msg and int(msg[2], 0) == int(i < 2), "Clock request or status")
            if i % 2:
                check(msg[1] == clocks[-1][1], "Clock channel changed")
            clocks.append((now, msg[1]))
            continue
        if event == "i2c_read":
            read = READ.fullmatch(body)
            check(read and pending is None, "Unexpected read or missing result")
            pending = (now, read[1])
            continue
        check(body == "i2c-1 n=2 ret=2", "Shared bus transfer failed")
        # The trace may start or stop midway through one transfer. Only a
        # complete pair of successful reads can count toward a phase.
        if pending is None:
            check(first_result and not clocks, "Missing read before result")
            first_result = False
            continue
        first_result = False
        start, address = pending
        pending = None
        if address == "018":
            check(down is None, "Missing second slider read")
            down = start
        elif down is not None:
            pairs.append((down, now))
            down = None
        else:
            check(first_read and not clocks, "Missing first slider read")
        first_read = False

    check(len(clocks) == 4, "Incomplete clock vote")
    on, ready, off, done = [t for t, _ in clocks]
    check(490_000 <= off - on < 1_000_000, "Unexpected vote duration")
    before = sum(end < on for _, end in pairs)
    during = sum(start > ready and end < off for start, end in pairs)
    after = sum(start > done for start, _ in pairs)
    check(before and during and after, "Need complete slider pairs in all three phases")
    return {
        "request_gap_us": off - on,
        "on_completion_us": ready - on,
        "off_completion_us": done - off,
        "slider_pairs": [before, during, after],
    }


if __name__ == "__main__":
    try:
        print(json.dumps(analyze(sys.stdin)))
    except ValueError as error:
        sys.exit(str(error))
