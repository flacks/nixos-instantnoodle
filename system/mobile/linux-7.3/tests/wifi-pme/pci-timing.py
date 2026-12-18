"""Bracket the first system wake within the Wi-Fi endpoint's noirq callback.

This optional check only reads saved traces. The ftrace lines are entries
to Linux functions, not observations that PCI writes reached hardware.
"""

import argparse
from pathlib import Path
import json
import re
from decode import decode, require

# Add these to the initial recorder filter on this particular build.
EXTRA = (
    "pci_pm_suspend_noirq",
    "pci_prepare_to_sleep",
    "pci_enable_wake",
    "pci_pme_active",
    "pci_set_power_state",
    "pci_set_low_power_state.isra.0",
    "pci_write_config_word",
)


def bracket(trace):
    events = []
    for line in trace.splitlines():
        m = re.search(r"-(\d+)\s+\[\d+\]\s+\S+\s+(\d+\.\d+): (.*)", line)
        if m:
            events.append((int(m[1]), round(float(m[2]) * 1e6), m[3]))
    begins = [
        i
        for i, (_, _, text) in enumerate(events)
        if text.startswith("device_pm_callback_start: ath11k_pci 0000:01:00.0,")
        and text.endswith("noirq bus [suspend]")
    ]
    require(len(begins) == 1, "ambiguous Wi-Fi noirq start")
    start = begins[0]
    pid, t0, _ = events[start]
    ends = [
        i
        for i, (worker, _, text) in enumerate(events)
        if i > start
        and worker == pid
        and text.startswith("device_pm_callback_end: ath11k_pci 0000:01:00.0,")
    ]
    require(
        ends and events[ends[0]][2].endswith("err=0"),
        "missing successful Wi-Fi callback",
    )
    end = ends[0]
    wakes = [
        i
        for i, (_, _, text) in enumerate(events)
        if text.startswith("pm_system_irq_wakeup <-")
    ]
    require(
        len(wakes) == 1 and start < wakes[0] < end,
        "wake outside callback or multiple wakes",
    )
    irq = events[wakes[0]][1]
    observations = []
    for worker, t, text in events[start + 1 : end]:
        if worker != pid or " <-" not in text:
            continue
        func, caller = text.split(" <-", 1)
        if func in EXTRA:
            observations.append((t, func, caller))
    names = [name for _, name, _ in observations]
    expected = [*EXTRA[:4], "pci_write_config_word", *EXTRA[4:]]
    if not observations:
        return dict(
            irq_after_callback_us=irq - t0,
            phase="unresolved",
            reason="no PCI entry probes",
        )
    require(names == expected, "unanticipated PCI call sequence")
    times = [t for t, _, _ in observations]
    require(
        times == sorted(times) and t0 <= times[0] <= times[-1] <= events[end][1],
        "out-of-order PCI trace",
    )
    first, second = [
        t for t, name, _ in observations if name == "pci_write_config_word"
    ]
    phase = "unresolved"
    if irq < first:
        phase = "before first write entry"
    elif first < irq < second:
        phase = "between write entries"
    elif second < irq:
        phase = "after second write entry"
    return dict(
        irq_after_callback_us=irq - t0,
        phase=phase,
        first_entry_us=first - t0,
        second_entry_us=second - t0,
        callers=[
            caller
            for _, name, caller in observations
            if name == "pci_write_config_word"
        ],
    )


def test():
    require(__debug__, "run with Python assertions enabled")

    def row(us, text, pid=22):
        return f"  worker-{pid} [001] .....  123.{us:06}: {text}"

    start = row(
        1,
        "device_pm_callback_start: ath11k_pci 0000:01:00.0, parent: 0000:00:00.0, noirq bus [suspend]",
    )
    end = row(150, "device_pm_callback_end: ath11k_pci 0000:01:00.0, err=0")
    names = [
        "pci_pm_suspend_noirq",
        "pci_prepare_to_sleep",
        "pci_enable_wake",
        "pci_pme_active",
        "pci_write_config_word",
        "pci_set_power_state",
        "pci_set_low_power_state.isra.0",
        "pci_write_config_word",
    ]
    data = [row(i * 10, f"{name} <-caller") for i, name in enumerate(names, 1)]

    def fixture(us, extra=()):
        wake = row(us, "pm_system_irq_wakeup <-irq_pm_handle_wakeup", 0)
        unrelated = row(66, "pci_write_config_word <-other", 93)
        return "\n".join(
            sorted(
                [start, *data, unrelated, wake, *extra, end],
                key=lambda line: line.split("123.")[1],
            )
        )

    for us, phase in [
        (45, "before first write entry"),
        (50, "unresolved"),
        (70, "between write entries"),
        (80, "unresolved"),
        (110, "after second write entry"),
    ]:
        assert bracket(fixture(us))["phase"] == phase
    for broken in [
        fixture(175),
        fixture(48, [data[-1]]),
        fixture(55).replace("pci_pme_active", "other"),
        fixture(76).replace("err=0", "err=-1"),
        fixture(46, [row(105, "pm_system_irq_wakeup <-irq")]),
    ]:
        try:
            bracket(broken)
        except ValueError:
            continue
        raise AssertionError("accepted ambiguous timing")
    print(
        "PASS IRQ before, between, after, same timestamp, unrelated worker and incomplete PCI sequence"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--filter", action="store_true")
    action.add_argument("--test", action="store_true")
    action.add_argument("--control", type=Path)
    args = parser.parse_args()
    if args.filter:
        print(*EXTRA, sep="\n")
    elif args.test:
        test()
    else:
        result = decode(args.control)
        require(
            result["root_first"] and not result["machine_intervals"],
            "different wake path",
        )
        require(
            all(
                r["first_requester"] == r["last_requester"] == "01:00.0"
                for r in result["samples"][2:4]
            ),
            "missing Wi-Fi PME",
        )
        print(json.dumps(bracket((args.control / "pm.trace").read_text()), indent=2))
