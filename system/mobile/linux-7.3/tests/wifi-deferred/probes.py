"""Correlate IPCR deferral with the synchronous WoW trace, keeping clocks separate."""
import json
import re
import sys
from pathlib import Path

# ftrace functions are shared by multiple MHI controllers. Require device
# labels from dynamic debug for attribution. Avoid binding modem activity
# or earlier boot messages to this reset.
def analyze(rows, log):
    def times(prefix, start=0, end=float("inf")):
        return sorted(t for t, name in rows if start < t < end and name.startswith(prefix))

    def unique(prefix):
        events = times(prefix)
        if len(events) != 1:
            raise ValueError(f"expected one {prefix}, found {len(events)}")
        return events[0]

    resume = unique("ath11k_wow_op_resume <-")
    done = unique("suspend_resume: dpm_complete[16] end")
    cb_end = times("device_pm_callback_end: ieee80211 phy0, err=", resume, done)
    if not cb_end:
        raise ValueError("missing PHY resume result")
    phy = cb_end[0]
    trace = {name: times(name+" <-", resume) for name in (
        "ath11k_core_reset", "ath11k_core_halt", "ath11k_mac_op_start",
        "mhi_power_down", "qcom_mhi_qrtr_remove", "mhi_create_devices",
        "driver_deferred_probe_add", "device_unblock_probing",
        "deferred_probe_work_func", "qcom_mhi_qrtr_probe",
        "ath11k_qmi_ops_new_server", "ath11k_qmi_msg_fw_init_done_cb",
        "ath11k_core_restart", "ath11k_mac_op_reconfig_complete")}
    trace.update(phy_end=[phy], dpm_complete_end=[done])

    lines = log.splitlines()
    bounds = [i for i,line in enumerate(lines) if "PM: suspend entry" in line]
    if not bounds:
        raise ValueError("cannot bound kernel log")
    lines = lines[bounds[-1]:]
    labels = {
        "halt": "Wi-Fi retention: radio halted for WoW restart",
        "defer": "mhi0_IPCR: Driver qcom_mhi_qrtr force probe deferral",
        "timeout": "WoW firmware restart timed out",
        "retry": "mhi0_IPCR: Retrying from deferred list",
        "bound": "mhi0_IPCR: Qualcomm MHI QRTR driver probed",
    }
    by_name = {key: [i for i,s in enumerate(lines) if text in s] for key,text in labels.items()}
    def ordered(parts):
        last = -1
        for values in parts:
            last = next((v for v in values if v > last), None)
            if last is None:
                return False
        return True
    late_bind = ordered(by_name.values())
    gate = ordered(trace[name] for name in (
        "ath11k_core_reset", "ath11k_core_halt", "ath11k_mac_op_start",
        "mhi_power_down", "qcom_mhi_qrtr_remove", "mhi_create_devices",
        "driver_deferred_probe_add", "phy_end", "device_unblock_probing",
        "qcom_mhi_qrtr_probe", "ath11k_qmi_msg_fw_init_done_cb", "ath11k_core_restart"))
    single = all(len(v)==1 for v in by_name.values())
    failed = bool(times("device_pm_callback_end: ieee80211 phy0, err=-110",resume,phy+1))
    return dict(wifi_deferral_seen=bool(by_name["defer"]),
                ordered_wifi_retry=late_bind, timeline_matches=gate,
                synchronous_wait_blocked=gate and late_bind and single and failed,
                log_indices=by_name, ftrace_boot_us=trace)

def read(directory):
    result = json.loads((directory/"result.json").read_text())
    control = directory/"control"
    if result["trace_lost"] or (control/"pm.trace-loss").read_text().strip() != "0":
        raise ValueError("lossy trace")
    rows = []
    for line in (control/"pm.trace").read_text().splitlines():
        if line.startswith("#") or not line.strip():
            continue
        event = re.search(r"-\d+\s+\[\d+\]\s+\S+\s+(\d+)\.(\d{6}): (.*)", line)
        if not event:
            raise ValueError("bad ftrace row")
        rows.append((int(event[1]+event[2]),event[3]))
    if len(rows) != result["trace_entries"]:
        raise ValueError("trace count mismatch")
    return analyze(rows, (directory/"late.fault").read_text())

if __name__ == "__main__":
    print(json.dumps(read(Path(sys.argv[1])), indent=2))
