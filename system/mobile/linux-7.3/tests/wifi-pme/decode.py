"""Decode read-only samples from one RC0 sleep. Report only valid requester IDs."""

import json
from pathlib import Path
import re
import sys


def require(condition, why):
    if not condition:
        raise ValueError(why)


def bdf(raw):
    if not raw & 0x10000:
        return None
    return f"{raw >> 8 & 255:02x}:{raw >> 3 & 31:02x}.{raw & 7}"


def parse(data):
    head, *lines = data.strip().splitlines()
    m = re.fullmatch(r"irq=(\d+) count=(\d+)", head)
    require(
        m and int(m[1]) > 0 and int(m[2]) == len(lines) == 5, "need one complete sleep"
    )
    fields = "phase start end rc root ep enabled armed first rtctl link lnkctl pm last".split()
    samples = []
    for i, line in enumerate(lines):
        parts = [v.split("=") for v in line.split()]
        require([v[0] for v in parts] == fields, "fields")
        row = {k: int(v, 10 if k in fields[:8] else 16) for k, v in parts}
        require(row["phase"] == i and not row["rc"], "read failed or phase missing")
        require(row["armed"] in (0, 1) and row["enabled"] in (0, 1), "invalid IRQ flag")
        require(
            0 <= row["start"] <= row["end"]
            and (not i or row["start"] >= samples[-1]["end"]),
            "timestamp order",
        )
        for field in fields[8:]:
            require(
                0
                <= row[field]
                < (0xFFFFFFFF if field in ("first", "last") else 0xFFFF),
                "bad read",
            )
        for field in ("first", "last"):
            raw = row[field]
            row[field + "_requester"] = bdf(raw)
            row[field + "_pending"] = bool(raw & 0x20000)
        row.update(
            pme_interrupt=bool(row["rtctl"] & 8),
            bw_interrupts=(row["lnkctl"] >> 10) & 3,
            bw_status=(row["link"] >> 14) & 3,
            root_pme=bool(row["pm"] & 0x8000),
            root_dstate=row["pm"] & 3,
        )
        samples.append(row)
    return int(m[1]), samples


def decode(folder):
    def read(name):
        return (folder / name).read_text().strip()

    irq, rows = parse(read("pme.after"))
    require(
        read("pme.before").splitlines()
        == [f"irq={irq} count=1", read("pme.after").splitlines()[1]],
        "baseline changed",
    )
    require(
        read("pm.trace-loss") == "0" and not read("alarm.left"),
        "trace lost or alarm pending",
    )
    trace = read("pm.trace")
    entries = re.search(r"entries-in-buffer/entries-written: (\d+)/(\d+)", trace)
    require(entries and int(entries[1]) == int(entries[2]) > 0, "trace incomplete")
    require(
        sum(
            bool(line.strip()) and not line.startswith("#")
            for line in trace.splitlines()
        )
        == int(entries[1]),
        "truncated trace file",
    )
    require(
        read("done") == "0" and read("wow.after") == "WoWLAN is disabled.", "unfinished"
    )
    require(trace.count("magic pkt: 1") == 1, "wrong trigger count")
    boundaries = re.findall(
        r" (\d+\.\d+): suspend_resume: (dpm_(?:suspend|resume)_noirq|machine_suspend)\[\d+\] (begin|end)",
        trace,
    )
    names = [(label, edge) for _, label, edge in boundaries]
    machine = [("machine_suspend", "begin"), ("machine_suspend", "end")]
    pairs = names[2:-2]
    require(
        names[:2] == [("dpm_suspend_noirq", "begin"), ("dpm_suspend_noirq", "end")]
        and names[-2:] == [("dpm_resume_noirq", "begin"), ("dpm_resume_noirq", "end")]
        and pairs == machine * (len(pairs) // 2),
        "missing PM boundaries",
    )
    gap = round((float(boundaries[-2][0]) - float(boundaries[1][0])) * 1e6)
    times = [float(t[0]) for t in boundaries]
    require(times == sorted(times), "backwards trace")
    rtc = re.fullmatch(r"rtc_arm=(\d+) target=(\d+)\s+(\d+)", read("rtc"))
    require(
        rtc and int(rtc[1]) <= int(rtc[3]) and int(rtc[1]) < int(rtc[2]),
        "invalid alarm",
    )
    # Userspace can recreate interfaces after thaw. Preserve this as a
    # failure of continuity, separate from changes during device suspend.
    thaw = list(
        re.finditer(r" (\d+\.\d+): suspend_resume: thaw_processes\[\d+\] end", trace)
    )
    require(
        len(thaw) == 1 and float(thaw[0][1]) >= float(boundaries[-1][0]),
        "missing thaw boundary",
    )
    changes = list(
        re.finditer(
            r": (drv_(?:add|remove)_interface|rdev_(?:start|stop)_p2p_device):", trace
        )
    )
    require(
        all(m.start() > thaw[0].end() for m in changes), "interface changed before thaw"
    )
    root_wake = int(read("wake-irq") or 0) == irq
    require(f"{irq}: wifi-rc0" in read("irqs").splitlines(), "wrong controller")
    reasons = re.findall(r"firmware reason=(\d+) \(([^)]+)\)", read("pm.kernel"))
    return dict(
        root_irq=irq,
        root_first=root_wake,
        reason=reasons,
        interface_events_after_thaw=[m[1] for m in changes],
        machine_intervals=len(pairs) // 2,
        noirq_gap_us=gap,
        rtc_remaining_s=int(rtc[2]) - int(rtc[3]),
        trace_entries=int(entries[1]),
        samples=rows,
    )


if __name__ == "__main__":
    print(json.dumps(decode(Path(sys.argv[1])), indent=2))
