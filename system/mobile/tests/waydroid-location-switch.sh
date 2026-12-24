#!/usr/bin/env bash
# Pass the packaged waydroid-location executable. Keep both buses and the
# dconf database private so this test can also run on a phone.
set -eu
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -m 700 "$work/runtime" "$work/config"
export XDG_RUNTIME_DIR="$work/runtime" XDG_CONFIG_HOME="$work/config" GIO_USE_VFS=local

timeout 15 dbus-run-session -- bash -seu -- "${1:?pass the waydroid-location executable}" "$work" <<'PRIVATE'
  export DBUS_SYSTEM_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS"
  key=/org/gnome/system/location/enabled
  dconf write "$key" false
  "$1" --socket "$2/nmea.sock" >"$2/bridge.log" 2>&1 &
  pid=$!
  trap "kill $pid 2>/dev/null || true" EXIT
  sleep 1
  kill -0 "$pid" || { cat "$2/bridge.log"; exit 1; }
  test ! -e "$2/nmea.sock"

  # The private bus has no GeoClue. Its first request proves the bridge woke.
  dconf write "$key" true
  for _ in $(seq 1 60); do
    grep -q 'GeoClue client failed' "$2/bridge.log" && break
    sleep 0.1
  done
  grep -q 'GeoClue client failed' "$2/bridge.log" || { cat "$2/bridge.log"; exit 1; }
  test -S "$2/nmea.sock"
  kill "$pid"
  wait "$pid"
  test ! -e "$2/nmea.sock"
  trap - EXIT
PRIVATE
echo "PASS: enabling desktop location wakes the waiting Waydroid bridge"
