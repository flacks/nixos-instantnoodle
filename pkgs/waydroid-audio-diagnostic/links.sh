#!/usr/bin/env bash
# No recordings, raw dumps, file paths or device names in the output.
set -euo pipefail
seconds=${1:-60}
[[ $seconds =~ ^[1-9][0-9]?$|^1[01][0-9]$|^120$ ]] || exit 2
root=$(dirname "$0")
test -r "$root/links.jq"
for tool in pw-dump jq stdbuf timeout date; do command -v "$tool" >/dev/null; done

# Timestamp receipt of each complete graph update. A normal timeout may
# truncate the last JSON array, which should never appear as a clear route.
origin=$(date +%s%6N)
set +e
timeout -k 2 "$seconds" stdbuf -oL pw-dump -mN 2>/dev/null |
  jq -nrc --unbuffered -f "$root/links.jq" 2>/dev/null |
  (
    count=0
    while IFS= read -r paths; do
      now=$(date +%s%6N) || exit 1
      delta=$((now - origin))
      (( delta >= 0 )) || exit 1
      printf '%d.%06d direct=%s\n' "$((delta / 1000000))" "$((delta % 1000000))" "$paths" || exit 1
      ((++count))
    done
    (( count > 0 ))
  )
status=("${PIPESTATUS[@]}")
set -e
if [[ ${status[*]} != '124 0 0' ]]; then
  echo 'link monitor incomplete' >&2
  exit 1
fi
