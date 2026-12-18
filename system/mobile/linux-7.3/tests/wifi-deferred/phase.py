"""Compare Wi-Fi boot interrupts before and after the WMI host wake call.

Microseconds are relative to command entry. Negative offsets are intentional.
Use only captures whose PCI mapping and loss checks have passed.
"""
import json
from pathlib import Path
import re
import sys
import wake


# Optional for the IRQ timing image only. Historical captures lack these probes.
CE = "ath11k_pcic_ce_irqs_enable"
EXT = "ath11k_pcic_ext_irq_enable"
TIMER = "ath11k_dp_rx_pktlog_start"
MONITOR = "ath11k_dp_service_mon_ring"
RESUME = "ath11k_wow_op_resume"
IRQ_PROBES = {CE, EXT, TIMER, MONITOR}


def irq_phase(rows, mapping, probes):
    if not probes.intersection(IRQ_PROBES):
        return {}
    if not (IRQ_PROBES | {RESUME}) <= probes:
        raise ValueError("partial station IRQ instrumentation")
    path = [RESUME, CE, EXT, TIMER, "ath11k_wow_wakeup", wake.COMMAND]
    calls = [(t, pid, e.split()[0]) for t, pid, e in rows
             if " <-" in e and e.split()[0] in path and t <= 0]
    if [name for _, _, name in calls] != path or len({pid for _, pid, _ in calls}) != 1:
        raise ValueError("incomplete or reordered station resume")
    times = {name: t for t, _, name in calls}
    # M0 can be recorded in softirq context on a different CPU.
    m0, = [t for t, _, e in rows if e == "mhi_tryset_pm_state: mhi0: PM state: M0"
           and times[RESUME] <= t <= times[CE]]
    irqs = re.findall(r"^(\d+): wifi-(ce\d+|DP_EXT_IRQ)$", mapping, re.M)
    names = [name for _, name in irqs]
    numbers = re.findall(r"^(\d+): ", mapping, re.M)
    required = ("ce0", "ce1", "ce2", "ce3", "ce5", "ce7", "ce8")
    if ("DP_EXT_IRQ" not in names or any(names.count(name) != 1 for name in required)
            or any(numbers.count(n) != 1 for n, _ in irqs)):
        raise ValueError("missing or ambiguous Wi-Fi data interrupt map")
    handlers = {f"irq_handler_entry: irq={n} name={name}" for n, name in irqs}
    early = [t for t, _, event in rows if t < times[CE] and
             (event in handlers or event.startswith(MONITOR + " <-"))]
    return dict(irq_phase=dict(calls_us=times, m0_to_ce_us=times[CE] - m0,
                               early_data_or_timer_us=early))


def analyze(path):
    control = path / "control"
    report = wake.read(path)
    events = wake.parse((control / "pm.trace").read_text())
    mapping = (control / "irqs").read_text()
    probes = set((control / "functions").read_text().split())
    boot_irq, = re.findall(r"^(\d+): wifi-bhi$", mapping, re.M)
    mhi = set(re.findall(r"^(\d+): wifi-mhi$", mapping, re.M))
    if not mhi or boot_irq in mhi:
        raise ValueError("incomplete Wi-Fi interrupt map")

    end, = [t for t, _, e in events if e == "suspend_resume: machine_suspend[1] end"]
    command = end + report["command_after_resume_us"]
    resets = [t for t, _, e in events if t >= end and e.startswith("ath11k_core_reset <-")]
    if resets and resets[0] <= command:
        raise ValueError("command does not precede reset")
    cap = min(command + 4_000_000, resets[0] if resets else events[-1][0] + 1)
    rows = [(t - command, pid, e) for t, pid, e in events if end <= t < cap]
    if any(a[0] > b[0] for a, b in zip(rows, rows[1:])):
        raise ValueError("unordered trace")

    def offsets(prefix):
        return [t for t, _, e in rows if e.startswith(prefix)]

    wakeup, = offsets("ath11k_wow_wakeup <-ath11k_wow_op_resume")
    if wakeup > 0 or "ath11k_wow_wakeup" not in probes:
        raise ValueError("missing wake function before WMI")
    boot = f"irq_handler_entry: irq={boot_irq} name=bhi"
    handlers = {f"irq_handler_entry: irq={irq} name=mhi" for irq in mhi}
    indices = [i for i, (_, _, e) in enumerate(rows) if e == boot]
    callbacks = "ath11k_mhi_op_status_cb <-mhi_intvec_threaded_handler"
    paired = []
    # Use indices to preserve trace order for events in the same microsecond.
    for i, stop in zip(indices, indices[1:] + [len(rows)]):
        irq = rows[i][0]
        samples = [j for j in range(i + 1, stop)
                   if rows[j][2].startswith("mhi_intvec_states: ")]
        item = dict(irq_us=irq, matched=False)
        if len(samples) == 1:
            j, = samples
            t, thread, text = rows[j]
            times = [at for at, pid, e in rows[j+1:stop]
                     if pid == thread and e.startswith(callbacks)]
            item.update(matched=True, sample=wake.controller_state(t, text),
                        irq_to_sample_us=t - irq,
                        callback_us=times if "ath11k_mhi_op_status_cb" in probes else None)
        paired.append(item)
    pm = []
    for t, _, e in rows:
        if e.startswith("mhi_tryset_pm_state: "):
            match = re.fullmatch(r"mhi_tryset_pm_state: mhi0: PM state: (.+)", e)
            if not match:
                raise ValueError("wrong MHI PM controller or format")
            pm.append(dict(us=t, state=match[1]))
    return dict(**irq_phase(rows, mapping, probes),
                wow_entry_us=wakeup, wifi_mhi_irq_us=[t for t, _, e in rows if e in handlers],
                pm=pm, wow_parse_us=offsets(wake.PARSER + " <-"),
                interrupts=paired, reset_observable="ath11k_core_reset" in probes,
                reset_us=report["first_reset_us"],
                gaps_us=[b["irq_us"] - a["irq_us"] for a, b in zip(paired, paired[1:])])


if __name__ == "__main__":
    print(json.dumps([analyze(Path(p)) for p in sys.argv[1:]], indent=2))
