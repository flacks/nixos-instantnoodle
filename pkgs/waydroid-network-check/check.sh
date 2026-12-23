#!/usr/bin/env bash
# Run once as root from the Linux side. Do not thaw or restart Android.
set -eu -o pipefail
export PATH=/run/current-system/sw/bin
export LC_ALL=C
(( EUID == 0 )) || { echo 'Run as root on the handset' >&2; exit 2; }
if (( $# > 1 )) || { (( $# == 1 )) && [[ ${1-} != --https ]]; }; then
    echo 'Usage: check.sh [--https]' >&2
    exit 2
fi

# Ask the kernel which path it would use. No packets leave the phone.
uplink=$(ip -4 route get 192.0.2.1 2>/dev/null | awk '
    NR == 1 {for (i=1; i<NF; i++) if ($i=="dev") print $(i+1)}
') || uplink=
case "$uplink" in
    wl*) echo uplink=wifi ;;
    qmapmux*|wwan*) echo uplink=cellular ;;
    "") echo uplink=unknown ;;
    *) echo uplink=other ;;
esac

# Use the same verified URL in both namespaces. A fixed address obtained
# from Linux is a control for Android DNS. Never print addresses or bodies.
fixed=skip
if [[ ${1-} == --https ]]; then
    fixed=$(timeout -k 1 4 getent ahostsv4 www.cloudflare.com | awk 'NR==1 {print $1}') || fixed=
    if [[ ! $fixed =~ ^([0-9]{1,3}\.){3}[0-9]{1,3}$ ]]; then
        fixed=unavailable
    fi
    code=$(curl -q -4 -s --noproxy '*' --max-time 4 -o /dev/null -w '%{http_code}' \
        https://www.cloudflare.com/cdn-cgi/trace) && rc=0 || rc=$?
    echo "host_normal_https=$code rc=$rc"
fi

container=(-P /var/lib/waydroid/lxc -n waydroid)
state=$(timeout -k 1 3 lxc-info "${container[@]}" -sH 2>/dev/null) || state=unknown
echo "container=$state"
frozen=$(awk '$1 == "frozen" && $2 ~ /^[01]$/ {print $2}' \
    /sys/fs/cgroup/lxc.payload.waydroid/cgroup.events 2>/dev/null) || frozen=
echo "frozen=${frozen:-unknown}"
if [[ $state != RUNNING || $frozen != 0 ]]; then
    echo guest=skipped
    exit 0
fi

# Android shell with INTERNET. No host environment, no changes to the system.
timeout -k 1 16 lxc-attach "${container[@]}" --clear-env --uid 2000 --gid 3003 \
    --set-var PATH=/system/bin:/vendor/bin -- /system/bin/sh -s -- "$fixed" <<'ANDROID' || echo "guest_incomplete=$?"
set -eu
set -o pipefail
test "$(id -u)" = 2000 && test "$(id -g)" = 3003 || exit 2
boot=$(getprop sys.boot_completed)
netd=$(getprop init.svc.netd)
echo "boot=${boot:-unknown} netd_state=${netd:-unknown}"
for service in system_server netd audioserver; do
    pid=$(pidof "$service") || pid=absent
    echo "$service=$pid"
done
getprop | awk '/^\[init.svc\..*\]: \[stopping\]/{n++}END{print "stopping=" n+0}'
ip -4 route show table all | awk '/^default .*dev eth0( |$)/{n++}END{print "eth0_defaults=" n+0}'
# Collect the active network only. Historical validation flags and
# capabilities on a second interface say nothing about this route.
if summary=$(timeout 3 dumpsys connectivity 2>/dev/null | awk '
    /^Active default network: ([0-9]+|none)$/ {active=$NF}
    /^ *NetworkAgentInfo\{network\{[0-9]+\}/ {
        split($0, fields, /[{}]/)
        if (match($0, /Capabilities: [A-Z0-9_&]+/)) {
            caps = substr($0, RSTART, RLENGTH)
            sub(/^Capabilities: /, "", caps)
            valid[fields[3]] = (caps ~ /(^|&)VALIDATED(&|$)/)
        }
    }
    END {
        print "default=" (active ? active : "unknown")
        print "validated=" ((active in valid) ? (valid[active] ? "yes" : "no") : "unknown")
    }'); then
    echo "$summary"
else
    echo default=unknown
    echo validated=unknown
fi
if [ "$1" != skip ]; then
    fixed=$1
    for mode in normal fixed; do
        set --
        if [ "$mode" = fixed ]; then
            if [ "$fixed" = unavailable ]; then
                echo guest_fixed_https=skipped
                continue
            fi
            set -- --resolve "www.cloudflare.com:443:$fixed"
        fi
        code=$(curl -q -4 -s --noproxy '*' --max-time 4 -o /dev/null -w '%{http_code}' "$@" \
            https://www.cloudflare.com/cdn-cgi/trace) && rc=0 || rc=$?
        echo "guest_${mode}_https=$code rc=$rc"
    done
fi
echo guest=complete
ANDROID
