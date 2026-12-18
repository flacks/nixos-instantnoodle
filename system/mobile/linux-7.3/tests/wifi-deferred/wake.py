"""Report Wi-Fi interrupts and responses relative to the WMI host wake call.

Count CE2 interrupts for three seconds after entry. First interrupts and
responses can occur later. Controller samples also include the interval
between machine wake and the command, with negative offsets.

Supply a directory for each validated timer capture. IRQs are matched by
the actual PCI mapping saved in that capture. Never infer packet contents
or a cause of failure from interrupt timing.
"""
import json
from pathlib import Path
import re
import sys

COMMAND = "ath11k_wmi_wow_host_wakeup_ind"
PARSER = "ath11k_wmi_tlv_wow_wakeup_host_parse"
WINDOW_US = 3_000_000


def parse(trace):
    events = []
    for line in trace.splitlines():
        if line.startswith("#") or not line.strip():
            continue
        m = re.search(r"-(\d+)\s+\[\d+\]\s+\S+\s+(\d+)\.(\d{6}): (.*)", line)
        if not m:
            raise ValueError("invalid trace line")
        events.append((int(m[2] + m[3]), int(m[1]), m[4]))
    count = re.search(r"entries-in-buffer/entries-written: (\d+)/(\d+)", trace)
    if not count or int(count[1]) != len(events) or int(count[2]) != len(events):
        raise ValueError("incomplete trace")
    return events


def controller_state(offset, event):
    m = re.fullmatch(r"mhi_intvec_states: mhi0: Local EE: (.+?) State: (.+?) "
                     r"Device EE: (.+?) Dev State: (.+)", event)
    if not m:
        raise ValueError("unexpected controller or MHI format")
    return dict(us=offset, host_ee=m[1], host_state=m[2],
                device_ee=m[3], device_state=m[4])


def inspect(trace, irqs, functions):
    if not {COMMAND, PARSER}.issubset(functions.split()):
        raise ValueError("missing WMI probes")
    events = [(t, text) for t, pid, text in parse(trace)]
    end, = [t for t, evt in events if evt == "suspend_resume: machine_suspend[1] end"]
    command, = [t for t, evt in events if t > end and evt.startswith(COMMAND + " <-")]
    if max(t for t, evt in events) < command + WINDOW_US:
        raise ValueError("partial wake window")

    def offsets(prefix):
        return [t - command for t, evt in events if t >= command and evt.startswith(prefix)]

    def interrupts(name):
        number, = re.findall(r"^(\d+): wifi-" + name + "$", irqs, re.M)
        prefix = f"irq_handler_entry: irq={number} name={name}"
        # Match the full name. Other controllers can also report 'bhi'.
        return [t - command for t, evt in events if t >= command and evt == prefix]

    tx, rx, boot = map(interrupts, ("ce3", "ce2", "bhi"))
    state = []
    for t, evt in events:
        if end <= t < command + 4_000_000 and evt.startswith("mhi_intvec_states: "):
            state.append(controller_state(t - command, evt))

    def first(values):
        return values[0] if values else None

    return dict(command_after_resume_us=command-end, first_ce3_us=first(tx),
                first_ce2_us=first(rx), ce2_in_first_3s=sum(t < WINDOW_US for t in rx),
                first_wow_parser_us=first(offsets(PARSER + " <-")),
                first_two_bhi_us=boot[:2], mhi0_state_samples=state,
                first_reset_us=first(offsets("ath11k_core_reset <-"))
                if "ath11k_core_reset" in functions.split() else None)


def read(path):
    control = path / "control"
    if (control / "pm.trace-loss").read_text().strip() != "0":
        raise ValueError("lost events")
    return inspect(*((control / f).read_text() for f in ["pm.trace", "irqs", "functions"]))


if __name__ == "__main__":
    print(json.dumps([read(Path(p)) for p in sys.argv[1:]], indent=2))
