"""Test the failed-WoW restart dependency on the patched Linux 7.3.7 tree.

Use the real global probe gate, PM resume ordering and ath11k completion
wait. Model one radio, a new IPCR device and immediate firmware readiness
on probe. A control retains the endpoint and needs no probe. This does
not exercise real QRTR, mac80211 locking or firmware.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from replay import function

if not __debug__:
    raise SystemExit("Assertions required")
root = Path(sys.argv[1])
ath = root / "drivers/net/wireless/ath/ath11k"
pm = root / "drivers/base/power/main.c"
dd = root / "drivers/base/dd.c"
mhi = root / "drivers/bus/mhi/host"


def ordered(file, name, *steps):
    body = function(file, name)
    offset = 0
    for step in steps:
        offset = body.index(step, offset) + len(step)
    return body


ordered(pm, "dpm_prepare", "device_block_probing();")
ordered(pm, "dpm_resume", "device_resume(dev, state, false);", "async_synchronize_full();")
ordered(pm, "dpm_complete", "device_complete(dev, state);", "device_unblock_probing();")
ordered(root / "net/mac80211/util.c", "ieee80211_reconfig", "res = drv_resume(local);",
        "if (res == 0)", "goto wake_up;", "reconfig_due_to_wowlan = true;",
        "res = drv_start(local);", "wake_up:", "local->in_reconfig = false;")
assert "#define ATH11K_RECONFIGURE_TIMEOUT_HZ (10 * HZ)" in (ath / "core.h").read_text()
assert "mhi_recovery_runtime_init(" not in (ath / "mhi.c").read_text()
ordered(ath / "mac.c", "ath11k_mac_op_start", "case ATH11K_STATE_RESTARTING:",
        "ret = ath11k_mac_wait_reconfigure(ab);", "ATH11K_FLAG_WOW_RECONFIG", "goto err;")
ordered(ath / "core.c", "ath11k_core_reset", "reinit_completion(&ab->reconfigure_complete);",
        "ath11k_core_post_reconfigure_recovery(ab);",
        "wait_for_completion_timeout(&ab->recovery_start,", "ath11k_hif_power_down(ab, false);",
        "ath11k_hif_power_up(ab);")
ordered(ath / "pci.c", "ath11k_pci_power_down", "ath11k_mhi_stop(ab_pci, is_suspend);")
ordered(ath / "mhi.c", "ath11k_mhi_stop", "if (is_suspend)", "else",
        "mhi_power_down(ab_pci->mhi_ctrl, true);")
ordered(mhi / "pm.c", "mhi_power_down", "__mhi_power_down(mhi_cntrl, graceful, true);")
ordered(mhi / "pm.c", "__mhi_power_down", "if (destroy_device)",
        "DEV_ST_TRANSITION_DISABLE_DESTROY_DEVICE", "flush_work(&mhi_cntrl->st_worker);")
ordered(mhi / "pm.c", "mhi_pm_disable_transition", "if (destroy_device)",
        "device_for_each_child(&mhi_cntrl->mhi_dev->dev, NULL, mhi_destroy_device);")
ordered(mhi / "main.c", "mhi_create_devices", "device_add(&mhi_dev->dev);")
ordered(root / "net/qrtr/mhi.c", "qcom_mhi_qrtr_probe", "mhi_prepare_for_transfer(mhi_dev);",
        "qrtr_endpoint_register(&qdev->ep,", "qcom_mhi_qrtr_queue_dl_buffers(mhi_dev);")
ordered(ath / "qmi.c", "ath11k_qmi_driver_event_work", "case ATH11K_QMI_EVENT_FW_INIT_DONE:",
        "queue_work(ab->workqueue, &ab->restart_work);")
ordered(ath / "core.c", "ath11k_core_restart", "ath11k_core_reconfigure_on_crash(ab);",
        "complete_all(&ab->reconfigure_complete);")

probe = ordered(dd, "really_probe", "if (defer_all_probes)", "return -EPROBE_DEFER;",
                "link_ret = device_links_check_suppliers(dev);")
gate = probe[probe.index("if (defer_all_probes)"):probe.index("link_ret = device_links_check_suppliers")]
defs = [
    function(dd, "device_block_probing"),
    function(dd, "device_unblock_probing"),
    "static int probe(void) {\n" + gate + "return 0;\n}",
    function(pm, "dpm_resume_end"),
    function(ath / "mac.c", "ath11k_mac_wait_reconfigure"),
]
fixture = Path(__file__).with_suffix(".c").read_text()
assert fixture.count("/* CALLBACKS */") == 1
code = fixture.replace("/* CALLBACKS */", "\n".join(defs))
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "probe-order"
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all", "-x", "c", "-",
                    "-o", str(exe)], input=code, text=True, check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
