"""Separate a timer wake, firmware restart and station retention from one capture.

Run after checking the trace archive with resume.py. No packet wake is inferred.
"""
import json
from pathlib import Path
import re
import sys


def classify(result, trace, kernel, samples, baseline):
    if result["trace_lost"]:
        raise ValueError("trace loss")
    events = []
    for line in trace.splitlines():
        if line.startswith("#") or not line.strip():
            continue
        m = re.search(r"-\d+\s+\[\d+\]\s+\S+\s+(\d+)\.(\d{6}): (.*)", line)
        if not m:
            raise ValueError("bad trace event")
        events.append((int(m[1] + m[2]), m[3]))
    if len(events) != result["trace_entries"]:
        raise ValueError("wrong trace count")

    def once(prefix, after=0):
        found = [t for t, name in events if t > after and name.startswith(prefix)]
        return found[0] if len(found) == 1 else None

    wake = once("ath11k_wow_op_resume <-")
    if not wake or kernel.count("PM: suspend entry") != 1:
        raise ValueError("cannot bound resume")
    log = kernel.split("PM: suspend entry")[1]
    node = {key: once(name + " <-", wake) for key, name in (
        ("handoff", "ieee80211_resume_restart_hw"),
        ("unblock", "device_unblock_probing"),
        ("work", "ieee80211_restart_work"),
        ("start", "ath11k_mac_op_start"),
        ("firmware", "ath11k_qmi_msg_fw_init_done_cb"),
        ("restart", "ath11k_core_restart"),
        ("complete", "ath11k_mac_op_reconfig_complete"))}
    node["thaw"] = once("suspend_resume: thaw_processes[0] begin", wake)
    phy = next((t for t, event in events if t > wake and event.startswith(
        "device_pm_callback_end: ieee80211 phy0, err=")), None)
    # A later open by userspace is distinct from another start inside
    # the worker. Report it, but keep the single-start clean check strict.
    starts = [t for t, name in events if t > wake and name.startswith("ath11k_mac_op_start <-")]
    before = [t for t in starts if node["complete"] and t < node["complete"]]
    after = [t for t in starts if node["complete"] and t > node["complete"]]
    first = before[0] if len(before) == 1 else None
    node["first_start_before_completion"] = first
    order = [node["handoff"], phy, node["unblock"], node["thaw"], node["work"],
             first, node["firmware"], node["restart"], node["complete"]]
    pm_ok = bool(phy and result["phy_errno"] == 0)
    clean = not result["faults"] and not re.search(
        r"WARNING:|BUG:|Oops:|timed out waiting for radio halt|firmware restart timed out|"
        r"failed to process regulatory info|failed to resume|unavailable upon resume", log)
    ordered = bool(pm_ok and all(order) and order == sorted(set(order))
                   and log.count("successfully recovered") == 1)
    restored = bool(ordered and clean and node["start"] == first)
    warnings = re.findall(r"WARNING:\s*(\S+)", log)
    link = []
    for row in samples.splitlines():
        at, carrier, changes, state = row.split()
        link.append((float(at), carrier == "1" and state == "associated", changes))
    complete = (len(link) == 18 and phy is not None and link[0][0] >= phy / 1e6 - 0.01
                and all(0.95 <= b[0]-a[0] <= 3.0 for a, b in zip(link, link[1:])))
    linked = bool(complete and all(item[1] for item in link[-3:])
                  and result["carrier_after"] == "1")
    continuous = bool(linked and result["carrier_changes"] == 0
                      and all(up and count == str(baseline) for _, up, count in link))
    alarm = ("pm8xxx_rtc_alarm" in result["first_handler"] and
             abs(result["machine_sleep_s"] - result["timer_s"]) < 2)
    reset_seen = any(t > wake and name.startswith(("ath11k_core_reset <-",
        "ath11k_core_restart <-", "ieee80211_restart_work <-", "ieee80211_resume_restart_hw <-",
        "ath11k_mac_op_start <-", "drv_remove_interface:", "drv_add_interface:"))
        for t, name in events)
    retained = bool(alarm and pm_ok and clean and continuous and not reset_seen
                    and result["station_resume"] == [0] and result["recorder_exit"] == 0
                    and "firmware crashed" not in log and "station suspended" in log
                    and "deauthenticating" not in log and "wlp1s0: associated" not in log)
    return dict(timer_wake=alarm, phy_returned_success=pm_ok, deferred_restart_finished=restored,
                ordered_restart=ordered, starts_after_completion_us=after,
                warning_sites=warnings, regulatory_error="failed to process regulatory info" in log,
                link_samples=len(link), link_observed=bool(complete), associated_at_end=linked,
                retention_evidence=retained, events_boot_us=node,
                packet_wake_tested=False)


def merge_warnings(log, extended):
    # Only add warning lines. Repeating other messages would change event counts.
    known = set(log.splitlines())
    extra = [line for line in extended.splitlines() if "WARNING:" in line and line not in known]
    return log + "\n" + "\n".join(extra)


def read(folder):
    control = folder / "control"
    links = control / "link.samples"
    result = json.loads((folder / "result.json").read_text())
    if (control / "pm.trace-loss").read_text().strip() != "0":
        raise ValueError("lossy trace")
    log = (folder / "late.fault").read_text()
    # Some builds report relative object paths such as mac80211/key.c.
    # A secondary, wake-only dmesg export may have caught a missing warning.
    extended = folder / "wake.extended"
    if extended.exists():
        log = merge_warnings(log, extended.read_text())
    return classify(result, (control / "pm.trace").read_text(),
                    log, links.read_text() if links.exists() else "",
                    json.loads((control / "energy.before").read_text())["wifi_changes"])


if __name__ == "__main__":
    print(json.dumps(read(Path(sys.argv[1])), indent=2))
