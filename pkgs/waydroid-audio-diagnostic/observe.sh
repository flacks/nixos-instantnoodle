#!/usr/bin/env bash
# Read-only handset sampler. Run as the desktop user with a noninteractive
# sudo grant for the guest status check. Does not create any recording stream.
set -euo pipefail
seconds=${1:-60}
[[ $seconds =~ ^[1-9][0-9]?$|^1[01][0-9]$|^120$ ]] || exit 2
filter=$(dirname "$0")/snapshot.jq
test -r "$filter"
for tool in pw-dump bluetoothctl jq timeout sudo; do command -v "$tool" >/dev/null; done
guest_mode() {
  local state
  state=$(sudo -n timeout 2 lxc-info -P /var/lib/waydroid/lxc -n waydroid -sH) || return 1
  if [[ $state != RUNNING ]]; then echo asleep; return; fi
  sudo -n timeout -k 1 3 lxc-attach -P /var/lib/waydroid/lxc -n waydroid \
    --clear-env --set-var PATH=/system/bin:/vendor/bin -- /system/bin/dumpsys -t 1 audio |
    awk '/^- Actual mode = MODE_/ {
      if ($5 == "MODE_IN_COMMUNICATION") mode="communication"
      else if ($5 == "MODE_IN_CALL") mode="cellular"
      else if ($5 == "MODE_NORMAL") mode="normal"
      else mode="other"
    } END {print mode ? mode : "unknown"}'
}
read -r start _ </proc/uptime
end=$((${start%.*} + seconds))
previous=
while read -r now _ </proc/uptime && (( ${now%.*} < end )); do
  n=$(timeout 2 bluetoothctl devices Connected 2>/dev/null |
        awk '/^Device / {n++} END {print n+0}') || n=unknown
  state=$(guest_mode 2>/dev/null) || state=unknown
  graph=$(timeout 2 pw-dump 2>/dev/null | jq -ce -f "$filter" 2>/dev/null) || graph=unknown
  current="links=$n android=$state pipewire=$graph"
  if [[ $current != "$previous" ]]; then
    printf '%s %s\n' "$now" "$current"
    previous=$current
  fi
  sleep 0.5
done
