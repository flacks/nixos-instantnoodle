# SPDX-License-Identifier: MIT
"""Check a stopped, filtered ftrace instance. Emit counts and times only."""

import argparse
import itertools
import json
import re
import sys

EVENT = re.compile(
    r"(?:^|\s)(\d+)\.(\d{6}): (rpmh_send_msg|rpmh_tx_done|i2c_read|i2c_result): (.*)"
)
SEND = re.compile(
    r"apps_rsc: tcs\(m\): (?P<channel>\d+) \[active\] cmd\(n\): 0 msgid: (?P<msgid>0x10108|0x10008) "
    r"addr: 0x42904 data: (?P<data>0x1|0x0|0) complete: 0"
)
ACK = re.compile(
    r"apps_rsc: ack: tcs-m: (?P<channel>\d+) addr: 0x42904 data: (?P<data>0x1|0x0|0)"
)
READ = re.compile(r"i2c-1 #1 a=(018|019) f=0001 l=3")

# Capture review limits based on the 10 Hz sensors and 200 ms polling.
# Success here cannot establish whether either Hall sample was fresh.
PAIR_LIMIT_US = 100_000
START_GAP_LIMIT_US = 400_000


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def events(lines, *, supply=False, mono=False):
    lines = iter(lines)
    header = next(lines, "").strip()
    if supply:
        # Overrun, commit overrun and dropped events on all eight CPUs.
        check(
            header == "# drop counters 24 total 0", "Incomplete supply trace counters"
        )
    check(
        re.fullmatch(r"# drop counters [1-9][0-9]* total 0", header),
        "Missing, malformed or nonzero trace loss counters",
    )
    if mono:
        check(
            next(lines, "").rstrip("\r\n") == "# trace_clock mono",
            "Missing mono trace clock",
        )
    for line in lines:
        line = line.strip()
        if line.startswith("#"):
            if mono:
                check(
                    not re.match(r"#\s*trace_clock\b", line, re.IGNORECASE),
                    "Repeated trace clock",
                )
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


def unique_fields(pairs):
    obj = dict(pairs)
    check(len(obj) == len(pairs), "Duplicate PMIC sample field")
    return obj


def check_samples(samples, on, ready, off, done):
    # The six-decimal mono clock uses ns2usecs() in kernel/trace/trace.c.
    # Require every endpoint to round strictly outside each boundary tick.
    phases = (
        ("idle", 0, None, on),
        ("requested", 1, ready, off),
        ("held", 1, ready, off),
        ("released", 0, done, None),
        ("idle-again", 0, done, None),
    )
    check(
        isinstance(samples, list) and len(samples) == len(phases),
        "Expected five PMIC samples",
    )
    previous = -1
    for sample, (phase, active, after, before) in zip(samples, phases):
        expected = {"enable": active, "settled": active, "users": 1 + active}
        fields = {"phase", "start_ns", "end_ns", "l12a", *expected}
        check(
            isinstance(sample, dict) and sample.keys() == fields,
            "Unexpected sample fields",
        )
        check(sample["phase"] == phase, "Unexpected PMIC phase")
        start, end = sample["start_ns"], sample["end_ns"]
        check(
            type(start) is int
            and type(end) is int
            and previous < start
            and 0 < end - start < 20_000_000,
            f"Invalid {phase} sample interval",
        )
        previous = end
        if after is not None:
            check((start + 500) // 1000 > after, f"Early {phase} sample")
        if before is not None:
            check((end + 500) // 1000 < before, f"Late {phase} sample")
        rail = {"software_enable": 1, "ready": 1, "follow_hwen": 128}
        l12a = sample["l12a"]
        check(
            isinstance(l12a, dict) and l12a.keys() == rail.keys(),
            "Unexpected L12A fields",
        )
        for obj, fields in ((sample, expected), (l12a, rail)):
            for key, value in fields.items():
                check(
                    type(obj[key]) is int and obj[key] == value,
                    f"Unexpected {phase} {key}",
                )


def analyze(lines, *, supply=False, confirmed_off=False, samples=None):
    check(samples is None or confirmed_off, "PMIC samples require --confirmed-off")
    check(not (confirmed_off and supply), "Conflicting trace modes")
    clock_only = supply or confirmed_off
    clocks = []
    pairs = []
    pending = down = None
    last = -1
    first_result = first_read = True
    for line in events(lines, supply=clock_only, mono=samples is not None):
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
            check(
                msg and int(msg["data"], 0) == int(i < 2),
                "Clock request or status",
            )
            if not i % 2:
                # Only the release experiment requests both responses.
                if confirmed_off:
                    check(msg["channel"] in {"0", "1"}, "Expected an active TCS")
                check(
                    msg["msgid"]
                    == ("0x10108" if i == 0 or confirmed_off else "0x10008"),
                    "Clock message ID",
                )
            else:
                check(msg["channel"] == clocks[-1][1], "Clock channel changed")
            clocks.append((now, msg["channel"]))
            continue
        check(not clock_only, "Expected only the BB3 transfers in the supply trace")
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
    if confirmed_off:
        # These measure traffic only. They cannot verify the PMIC samples
        # or measure the time spent submitting the request before tracing.
        check(0 < ready - on < 20_000, "Missing or late BB3 on completion")
        check(0 < done - off < 20_000, "Missing or late BB3 off completion")
        check(100_000 <= off - ready < 1_000_000, "Unexpected hold after BB3 on")
    else:
        check(490_000 <= off - on < 1_000_000, "Unexpected vote duration")
    timing = {
        "request_gap_us": off - on,
        "on_completion_us": ready - on,
        "off_completion_us": done - off,
    }
    if clock_only:
        check(on < ready < off < done, "Ambiguous clock completion timing")
        if samples is not None:
            check_samples(samples, on, ready, off, done)
        return timing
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
        **timing,
        "slider_pairs": [before, during, after],
        **pair_timing(pairs),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--supply",
        action="store_true",
        help="expect only BB3 traffic with BB3 and L12A enable addresses traced",
    )
    mode.add_argument(
        "--confirmed-off",
        action="store_true",
        help="expect the 100 ms experiment with response requests in both directions",
    )
    parser.add_argument(
        "--samples",
        metavar="FILE",
        help="check five monotonic PMIC samples against a mono --confirmed-off trace",
    )
    args = parser.parse_args()
    try:
        if args.samples is not None:
            check(args.confirmed_off, "--samples requires --confirmed-off")
            with open(args.samples, encoding="utf-8") as stream:
                args.samples = json.load(stream, object_pairs_hook=unique_fields)
            check(args.samples is not None, "Expected PMIC sample array")
        print(json.dumps(analyze(sys.stdin, **vars(args))))
    except (ValueError, OSError) as error:
        sys.exit(str(error))
