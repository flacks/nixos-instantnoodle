"""Every damaged handoff should compile but fail its behavioral checks."""
from pathlib import Path
import sys, subprocess, tempfile, shutil, resource
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
if not __debug__:
    raise SystemExit("Assertions required")
check = Path(__file__).with_name("check.py")
mac = "net/mac80211/util.c"
wow = "drivers/net/wireless/ath/ath11k/wow.c"
with tempfile.TemporaryDirectory() as tmp:
    target = Path(tmp) / "tree"
    for f in ["drivers/base/dd.c", *("drivers/net/wireless/ath/ath11k/"+n for n in ["wow.c","mac.c","core.c"]),
              *("net/mac80211/"+n for n in ["iface.c","main.c","util.c","pm.c"])]:
        (target/f).parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(Path(sys.argv[1])/f,target/f)
    for name,f,a,b in [
        ("closed handshake skipped",mac,"if (!local->open_count && !deferred)", "if (!local->open_count)"),
        ("closed stop omitted",mac,"drv_stop(local, false);","if (false) drv_stop(local, false);"),
        ("duplicate restart",mac,"if (!local->in_reconfig)","if (1)"),
        ("callback restart",mac,"if (local->wow_restart_pending) {","if (false) {"),
        ("self cancellation",mac,"&& !reconfig_due_to_wowlan)\n\t\tcancel_work_sync",")\n\t\tcancel_work_sync"),
        ("duplicate station restart",mac,"if (in_reconfig && !deferred)","if (in_reconfig)"),
        ("early traffic",mac,"local->started = false;\n\t\t\tlocal->resuming", "local->started = true;\n\t\t\tlocal->resuming"),
        ("lost pending bit",mac,"local->wow_restart_pending = false;","local->wow_restart_pending = true;"),
        ("unmarked early restart",wow,"ret = ath11k_wow_defer_restart(ar);","ret = 0;"),
        ("missing key invalidation",mac,"ieee80211_resume_disconnect(&sdata->vif);","if (false) ieee80211_resume_disconnect(&sdata->vif);"),
    ]:
        path = target / f
        text = path.read_text()
        assert text.count(a) == 1, (name,a)
        path.write_text(text.replace(a,b))
        r=subprocess.run([sys.executable,"-B",check,target,sys.argv[2]],capture_output=True,text=True)
        assert r.returncode and "Assertion " in r.stderr,(name, r.stderr[:400])
        path.write_text(text)
        print("Rejected", name)
