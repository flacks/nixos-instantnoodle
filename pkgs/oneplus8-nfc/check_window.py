# SPDX-License-Identifier: MIT
"""Check a stopped, filtered ftrace instance. Emit counts and times only."""

import itertools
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

# Capture review limits based on the 10 Hz sensors and 200 ms polling.
# Success here cannot establish whether either Hall sample was fresh.
PAIR_LIMIT_US = 100_000
START_GAP_LIMIT_US = 400_000


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def events(lines):
    lines = iter(lines)
    check(
        re.fullmatch(r"# drop counters [1-9][0-9]* total 0", next(lines, "").strip()),
        "Missing, malformed or nonzero trace loss counters",
    )
    for line in lines:
        line = line.strip()
        if line.startswith("#"):
            check(
                not re.match(r"#\s*drop", line, re.IGNORECASE),
                "Repeated trace loss counters",
            )
        elif line:
            yield line


def pair_timing(pairs):
    check(len(pairs) >= 2, "Need two or more complete slider pairs")
    spans = [end - start for start, end in pairs]
    gaps = [b[0] - a[0] for a, b in itertools.pairwise(pairs)]
    check(max(spans) < PAIR_LIMIT_US, "Slider pair took at least 100 ms")
    check(max(gaps) < START_GAP_LIMIT_US, "Slider poll starts at least 400 ms apart")
    return {
        "min_pair_us": min(spans),
        "max_pair_us": max(spans),
        "min_start_gap_us": min(gaps),
        "max_start_gap_us": max(gaps),
    }


def analyze(lines):
    clocks = []
    pairs = []
    pending = down = None
    last = -1
    first_result = first_read = True
    for line in events(lines):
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
            if read[1] == "018":
                check(down is None, "Missing second slider read")
            elif down is None:
                check(first_read and not clocks, "Missing first slider read")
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
            down = start
        elif down is not None:
            pairs.append((down, now))
            down = None
        else:
            check(
                now - start < PAIR_LIMIT_US, "Partial slider pair took at least 100 ms"
            )
        first_read = False

    check(len(clocks) == 4, "Incomplete clock vote")
    on, ready, off, done = [t for t, _ in clocks]
    check(490_000 <= off - on < 1_000_000, "Unexpected vote duration")
    before = sum(end < on for _, end in pairs)
    during = sum(start > ready and end < off for start, end in pairs)
    after = sum(start > done for start, _ in pairs)
    check(before and during, "Need complete slider pairs before and during the vote")
    check(after >= 2, "Need two complete slider pairs after release")
    # A clipped final poll cannot count toward a phase. Still reject a
    # delay already visible at the end of the capture.
    if pending and pending[1] == "018":
        down = pending[0]
    if down is not None:
        check(last - down < PAIR_LIMIT_US, "Partial slider pair took at least 100 ms")
        check(down - pairs[-1][0] < START_GAP_LIMIT_US, "Late partial slider poll")
    return {
        "request_gap_us": off - on,
        "on_completion_us": ready - on,
        "off_completion_us": done - off,
        "slider_pairs": [before, during, after],
        **pair_timing(pairs),
    }


if __name__ == "__main__":
    try:
        print(json.dumps(analyze(sys.stdin)))
    except ValueError as error:
        sys.exit(str(error))
