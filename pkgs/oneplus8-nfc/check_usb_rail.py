# SPDX-License-Identifier: MIT
"""Replay one USB runtime PM cycle with BB3 idle. No device access."""

import argparse
import json
import re
import sys

from check_window import check, events, unique_fields

STAMP = re.compile(r"(\d+)\.(\d{6}): (.+)")
SUSPEND = re.compile(
    r"rpm_suspend: a600000\.usb flags-([89a]) cnt-0 +dep-0 +auto-1 p-0 irq-0 child-0"
)
RESUME = re.compile(
    r"rpm_resume: a600000\.usb flags-0 cnt-1 +dep-0 +auto-0 p-0 irq-0 child-0"
)
SEND = re.compile(
    r"rpmh_send_msg: apps_rsc: tcs\(m\): ([01]) \[active\] cmd\(n\): 0 msgid: (0x10[01]08) "
    r"addr: 0x42304 data: (0x[01]|0) complete: 0"
)
DONE = re.compile(
    r"rpmh_tx_done: apps_rsc: ack: tcs-m: ([01]) addr: 0x42304 data: (0x[01]|0)"
)


def timeline(lines):
    result = []
    for line in events(lines, supply=True, mono=True):
        match = STAMP.fullmatch(line)
        check(match, "Unexpected trace format")
        now = int(match[1]) * 1_000_000 + int(match[2])
        check(not result or now > result[-1][0], "Ambiguous trace order")
        result.append((now, match[3]))
    return result


def transition(rows, enable):
    action = "enable" if enable else "disable"
    check(
        rows[0][1] == f"regulator_{action}: name=vreg_l12a_1p8",
        "Missing L12A transition",
    )
    send = SEND.fullmatch(rows[1][1])
    check(
        send
        and send[2] == ("0x10108" if enable else "0x10008")
        and int(send[3], 0) == enable,
        "Unexpected L12A request",
    )
    # On disable, the regulator callback can finish before the local TCS.
    complete = f"regulator_{action}_complete: name=vreg_l12a_1p8"
    tx, callback = rows[2:]
    if not enable and tx[1] == complete:
        tx, callback = callback, tx
    done = DONE.fullmatch(tx[1])
    check(
        done and done[1] == send[1] and int(done[2], 0) == enable,
        "Missing or mismatched TCS completion",
    )
    check(callback[1] == complete, "Missing regulator completion")
    return tx[0] - rows[1][0], callback[0] - tx[0]


def observation(row, phase, active):
    expected = {
        "phase": phase,
        "runtime": "active" if active else "suspended",
        "regulator": "enabled" if active else "disabled",
        "users": active,
        "usage": active,
        "enable": 0,
        "settled": 0,
    }
    check(
        isinstance(row, dict)
        and row.keys() == {*expected, "start_ns", "end_ns", "l12a"},
        "Unexpected sample fields",
    )
    for key, value in expected.items():
        check(
            type(row[key]) is type(value) and row[key] == value,
            f"Unexpected {phase} {key}",
        )
    flags = row["l12a"]
    check(
        isinstance(flags, dict)
        and flags.keys() == {"software_enable", "follow_hwen", "ready"}
        and all(type(v) is int for v in flags.values()),
        "Unexpected L12A fields",
    )
    check(
        flags["software_enable"] == active and flags["follow_hwen"] == 128,
        "Unexpected L12A control",
    )
    # Record READY independently when the final Linux request has gone away.
    check(
        flags["ready"] in (0, 1) and (not active or flags["ready"] == 1),
        "Unexpected L12A status",
    )
    return flags["ready"]


def analyze(lines, samples):
    log = timeline(lines)
    # The timer and workqueue can retry autosuspend before a single release.
    check(len(log) >= 10, "Incomplete USB cycle")
    requests, off, resume, on = log[:-9], log[-9:-5], log[-5], log[-4:]
    suspend = [SUSPEND.fullmatch(body) for _, body in requests]
    check(all(suspend), "Expected USB autosuspend")
    # RPM_AUTO | RPM_ASYNC only queues work. A later call must run it.
    check(suspend[-1][1] != "9", "Missing USB suspend worker")
    check(RESUME.fullmatch(resume[1]), "Expected USB resume")
    off_us, delta = transition(off, False)
    on_us, _ = transition(on, True)

    # The USB samples include sysfs reads outside the timed PMIC reader.
    # Require the entire interval to fit strictly inside its phase.
    phases = (
        ("before", 1, -1, requests[0][0]),
        ("suspended", 0, off[-1][0], resume[0]),
        ("held", 0, off[-1][0], resume[0]),
        ("resumed", 1, on[-1][0], None),
        ("after", 1, on[-1][0], None),
    )
    check(
        isinstance(samples, list) and len(samples) == len(phases),
        "Expected five USB samples",
    )
    ready = []
    last = -1
    for row, (phase, active, lower, upper) in zip(samples, phases):
        value = observation(row, phase, active)
        start, end = row["start_ns"], row["end_ns"]
        check(
            type(start) is int
            and type(end) is int
            and last < start < end
            and (start + 500) // 1000 > lower
            and (upper is None or (end + 500) // 1000 < upper),
            f"Invalid {phase} sample interval",
        )
        last = end
        if not active:
            ready.append(value)
    return {
        "disable_tx_us": off_us,
        "disable_complete_minus_tx_done_us": delta,
        "enable_tx_us": on_us,
        "suspended_ready": ready,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--samples", required=True, metavar="FILE")
    args = parser.parse_args()
    try:
        with open(args.samples, encoding="utf-8") as stream:
            samples = json.load(stream, object_pairs_hook=unique_fields)
        print(json.dumps(analyze(sys.stdin, samples)))
    except (ValueError, OSError) as error:
        sys.exit(str(error))
