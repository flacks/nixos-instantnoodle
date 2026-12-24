#!/usr/bin/env bash
# Read-only handset sampler. Run as the desktop user with a noninteractive
# sudo grant for the guest status check. Does not create any recording stream.
set -euo pipefail
seconds=${1:-60}
[[ $seconds =~ ^[1-9][0-9]?$|^1[01][0-9]$|^120$ ]] || exit 2
root=$(dirname "$0")
test -r "$root/snapshot.jq" && test -r "$root/events.jq"
for tool in pw-dump bluetoothctl jq timeout sudo date journalctl; do command -v "$tool" >/dev/null; done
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
# One short journal query after sampling also catches controller restarts
# between samples. Use the same relative time base in both output sections.
origin=$(date +%s%6N)
read -r start _ </proc/uptime
end=$((${start%.*} + seconds))
previous=
while read -r now _ </proc/uptime && (( ${now%.*} < end )); do
  sampled=$(date +%s%6N)
  n=$(timeout 2 bluetoothctl devices Connected 2>/dev/null |
        awk '/^Device / {n++} END {print n+0}') || n=unknown
  state=$(guest_mode 2>/dev/null) || state=unknown
  graph=$(timeout 2 pw-dump 2>/dev/null | jq -ce -f "$root/snapshot.jq" 2>/dev/null) || graph=unknown
  current="links=$n android=$state pipewire=$graph"
  if [[ $current != "$previous" ]]; then
    delta=$((sampled - origin))
    printf '%d.%06d %s\n' "$((delta / 1000000))" "$((delta % 1000000))" "$current"
    previous=$current
  fi
  sleep 0.5
done

# Do not elevate for log access. Only the three selected sources can match.
if ! timeout 3 journalctl -q -k -n 1 --no-pager -o json --output-fields=_TRANSPORT 2>/dev/null |
  jq -e '._TRANSPORT == "kernel"' >/dev/null 2>&1; then
  echo "radio=journal-unavailable"
  exit 0
fi
if ! timeout 5 journalctl -q -b --no-pager -o json \
  --since="@${origin%??????}.${origin: -6}" --until="@$(date +%s.%6N)" \
  --output-fields=_TRANSPORT,_SYSTEMD_UNIT,_SYSTEMD_USER_UNIT,MESSAGE \
  _TRANSPORT=kernel + _SYSTEMD_UNIT=bluetooth.service + _SYSTEMD_USER_UNIT=wireplumber.service 2>/dev/null |
  jq -r --argjson origin "$origin" -f "$root/events.jq" 2>/dev/null; then
  echo "radio=journal-incomplete"
fi
