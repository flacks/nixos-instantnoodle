"""Run the actual host and guest scripts with synthetic command results only."""
from pathlib import Path
import os
import subprocess
import unittest

SCRIPT = Path(__file__).with_name("check.sh")
FAKES = r"""
lxc-info() { echo "$STATE"; }
timeout() {
    if [[ $1 == -k ]]; then shift 2; fi
    shift
    "$@"
}
getent() { [[ $DNS != missing ]] || return 2; echo '192.0.2.5 STREAM internal'; }
curl() {
    if [[ "$*" == *--resolve* ]]; then echo 200; return; fi
    if [[ $DNS == bad ]]; then echo 000; return 6; fi
    echo 200
}
lxc-attach() {
    echo attached
    [[ "$*" == *"--uid 2000 --gid 3003"* ]] || return 99
    [[ $STATE == RUNNING ]] || return 98
    [[ $GUEST != timeout ]] || return 124
    # Interpret the fixed guest script without starting Android.
    local fixed="${!#}"
    set -- "$fixed"
    ( source /dev/stdin )
}
ip() {
    if [[ $1 == -4 && $3 == get ]]; then
        echo '192.0.2.1 via 192.0.2.2 dev wlp1s0 secret'
    else
        echo 'default via 192.0.2.1 dev eth0'
    fi
}
id() { if [[ "${1-}" == -u ]]; then echo 2000; else echo 3003; fi; }
getprop() {
    case "${1-}" in
       sys.boot_completed) echo 1 ;;
       init.svc.netd) echo running ;;
       *) echo '[init.svc.netd]: [running]'
          if [[ $GUEST == stuck ]];then echo '[init.svc.secret]: [stopping]'; fi ;;
    esac
}
pidof() { echo 123; }
dumpsys() {
    if [[ $GUEST == nodump ]]; then return 1; fi
    if [[ $GUEST == absent ]]; then echo "Active default network: none"; return; fi
    echo 'Active default network: 100'
    echo 'Current Networks:'
    echo '  NetworkAgentInfo{network{101} secret Capabilities: INTERNET&VALIDATED&NOT_ROAMING'
    if [[ "$GUEST" == other ]]; then
        echo '  NetworkAgentInfo{network{100} secret EVER_VALIDATED_NOT_AVOIDED_WHEN_BAD Capabilities: INTERNET&NOT_SUSPENDED'
    else
        echo '  NetworkAgentInfo{network{100} secret Capabilities: INTERNET&VALIDATED&NOT_ROAMING'
    fi
}
"""


class NetworkCheck(unittest.TestCase):
    def check(self, state="RUNNING", frozen="0", dns="ok", guest="ok", active=False):
        script = SCRIPT.read_text()
        script = script.replace("(( EUID == 0 ))", "true")
        script = script.replace("export PATH=/run/current-system/sw/bin", ":")
        script = script.replace("/sys/fs/cgroup/lxc.payload.waydroid/cgroup.events",
                                '<(echo "frozen $FROZEN")')
        run = subprocess.run(["bash", "-c", FAKES + script, "check", *(["--https"] if active else [])],
                             env={"PATH": os.environ["PATH"], "STATE": state, "FROZEN": frozen, "DNS": dns, "GUEST": guest},
                             text=True, capture_output=True, timeout=3)
        self.assertEqual(run.stderr, "")
        self.assertNotIn("secret", run.stdout)
        self.assertNotIn("192.0.2", run.stdout)
        self.assertEqual(run.returncode, 0, (run.stdout, run.stderr))
        return run.stdout

    def test_frozen_or_stopped(self):
        for state, frozen in [("FROZEN", "1"), ("RUNNING", "1"), ("STOPPED", "0"), ("RUNNING", "unknown")]:
            out = self.check(state, frozen)
            self.assertNotIn("attached", out)
            self.assertIn("guest=skipped", out)
            self.assertIn("frozen=" + frozen, out)

    def test_passive(self):
        out = self.check()
        self.assertIn("validated=yes", out)
        self.assertNotIn("https", out)
        self.assertIn("uplink=wifi", out)
        self.assertIn("eth0_defaults=1", out)
        self.assertIn("guest=complete", out)

    def test_other_network(self):
        self.assertIn("validated=no", self.check(guest="other"))

    def test_dns(self):
        out = self.check(dns="bad", active=True)
        self.assertIn("guest_fixed_https=200", out)
        self.assertIn("guest_normal_https=000 rc=6", out)

    def test_host_lookup_missing(self):
        out = self.check(dns="missing", active=True)
        self.assertIn("guest_fixed_https=skipped", out)
        self.assertIn("guest_normal_https=200", out)

    def test_no_active_route(self):
        out = self.check(guest="absent")
        self.assertIn("default=none", out)
        self.assertIn("validated=unknown", out)

    def test_no_connectivity_dump(self):
        out = self.check(guest="nodump", active=True)
        self.assertIn("validated=unknown", out)
        self.assertIn("guest_normal_https=200", out)
        self.assertIn("guest_fixed_https=200", out)

    def test_stuck(self):
        self.assertIn("stopping=1", self.check(guest="stuck"))

    def test_timeout(self):
        self.assertIn("guest_incomplete=124", self.check(guest="timeout"))

if __name__ == "__main__":
    unittest.main()
