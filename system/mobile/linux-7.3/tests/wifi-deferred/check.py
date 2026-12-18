"""Exercise the deferred WoW handoff with actual 7.3.7 callback bodies.

Arguments are the patched tree (can be sparse) and the original Linux tree.
The hardware setup, station upload, locks, timers and scheduling are fakes.
Reuse the single-station fixture of the failed synchronous experiment.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

base = Path(__file__).resolve().parent.parent / "wifi-recovery"
sys.path.insert(0, str(base))
from replay import function, once

if not __debug__:
    raise SystemExit("requires assertions")
root, linux = map(Path, sys.argv[1:])
mac = root / "net/mac80211"
ath = root / "drivers/net/wireless/ath/ath11k"
util = mac / "util.c"
ops = ath / "mac.c"
dd = root / "drivers/base/dd.c"

def part(text, begin, end):
    start = text.index(once(text, begin))
    return text[start:text.index(once(text, end), start)]

f = (base / "replay.c").read_text()
f = f[:f.index("static int wait_for_completion_timeout(")]
def replace(old, new):
    global f
    f = f.replace(once(f, old), new)

replace("struct ieee80211_vif { int marker; };",
        "struct ieee80211_vif { struct ath11k_vif *drv_priv; int valid_links, type; };")
replace("struct { struct ath11k_vif *drv_priv; int valid_links; } vif;", "struct ieee80211_vif vif;")
replace("struct ath11k_pdev *pdev;", "struct ath11k_pdev *pdev; struct ieee80211_hw *hw;")
replace("bool resuming,", "int open_count, virt_monitors; bool wowlan, wow_restart_pending, started, resuming,")
replace("#define ieee80211_restart_hw(a) (restarts++)", "")
replace("enum ieee80211_reconfig_type { IEEE80211_RECONFIG_TYPE_RESTART };",
        "enum ieee80211_reconfig_type { IEEE80211_RECONFIG_TYPE_RESTART, IEEE80211_RECONFIG_TYPE_SUSPEND };")
replace("#define ieee80211_flush_completed_scan(a,b) ((void)0)", "")
f += Path(__file__).with_suffix(".c").read_text()

probe = part(function(dd, "really_probe"), "if (defer_all_probes)", "link_ret = device_links_check_suppliers")
start = function(ops, "ath11k_mac_op_start")
a = start.index("	ret = ath11k_wmi_pdev_set_param")
b = start.index("	mutex_unlock(&ar->conf_mutex);", a)
start = start[:a] + "	ret = setup(pdev); if (ret) goto err;\n" + start[b:]
reconfig = function(util, "ieee80211_reconfig")
# Keep resume dispatch, drv_start errors and the final wake path. Skip
# unsupported features and replace the hardware upload by a list attach.
decls = part(reconfig, "	bool deferred =", "	struct ieee80211_sub_if_data *sched_scan_sdata;")
reconfig = (reconfig[:reconfig.index("	struct ieee80211_chanctx *ctx;")] +
            "	int res;\n" + decls + reconfig[reconfig.index("	bool suspended ="):])
reconfig = reconfig[:reconfig.index("	/* setup fragmentation threshold */")] + """
	upload(local);
 wake_up:
""" + reconfig[reconfig.index("	if (local->open_count && (!suspended || reconfig_due_to_wowlan))"):]
restart = function(mac / "main.c", "ieee80211_restart_hw")
once(restart, "queue_work(system_freezable_wq, &local->restart_work);")
invalid = function(util, "ieee80211_reconfig_disconnect")
assert invalid.index("!local->resuming") < invalid.index("sdata->flags |= flag;") < invalid.index("key->flags |= KEY_FLAG_TAINTED;")
worker = function(mac / "main.c", "ieee80211_restart_work")
assert worker.index("rtnl_lock();") < worker.index("wiphy_lock(") < worker.index("ret = ieee80211_reconfig(local);") < worker.index("cfg80211_shutdown_all_interfaces(")
guard = "	if (local->wow_restart_pending)\n		return -EBUSY;"
for name, op, boundary in [("pm.c","__ieee80211_suspend","if (!local->open_count)"),
                           ("iface.c","ieee80211_check_concurrent_iface","list_for_each_entry(")]:
    code = function(mac / name, op)
    assert code.index(once(code, guard)) < code.index(boundary)

lst = linux / "include/linux/list.h"
defs = [function(lst, "INIT_LIST_HEAD"),
        function(linux / "lib/list_debug.c", "__list_add_valid_or_report"),
        "#define __list_add_valid __list_add_valid_or_report",
        *(function(lst, n) for n in ("__list_add","list_add","__list_del","__list_del_entry","list_del_init")),
        "static int try_probe(void) {" + probe + "return 0;}",
        function(dd, "device_block_probing"), function(dd, "device_unblock_probing"),
        restart,
        function(util, "ieee80211_resume_restart_hw"),
        function(ath / "core.c", "ath11k_core_halt"),
        *(function(ath / "wow.c", n) for n in ("ath11k_wow_defer_restart", "ath11k_wow_wait_for_halt", "ath11k_wow_op_resume")),
        function(ops, "ath11k_mac_wait_reconfigure"), start,
        function(ops, "ath11k_mac_op_reconfig_complete"),
        function(ath / "core.c", "ath11k_core_post_reconfigure_recovery"),
        function(util, "ieee80211_handle_reconfig_failure"),
        function(linux / "net/mac80211/driver-ops.c", "drv_start"),
        function(linux / "net/mac80211/driver-ops.c", "drv_remove_interface"),
        reconfig]
replace("/* CALLBACKS */", "\n".join(defs))
replace("local->ops->start(&local->hw)", "ath11k_mac_op_start(&local->hw)")
station = function(ops, "ath11k_mac_op_add_interface")
unregister = function(mac / "main.c", "ieee80211_unregister_hw")
reset = once(unregister, "local->wow_restart_pending = false;")
assert unregister.index("ieee80211_remove_interfaces(local);") < unregister.index(reset) < unregister.index("rtnl_unlock();")
replace("/* UNREGISTER */", reset.replace("local->", "l."))
replace("/* ATTACH */", "\n".join(once(station, line) for line in [
    "memset(arvif, 0, sizeof(*arvif));", "INIT_LIST_HEAD(&arvif->list);",
    "list_add(&arvif->list, &ar->arvifs);"]))
with tempfile.TemporaryDirectory() as d:
    out = Path(d) / "test"
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all", "-x", "c", "-", "-o", str(out)],
                   input=f, text=True, check=True)
    subprocess.run([str(out)], timeout=5, check=True)
