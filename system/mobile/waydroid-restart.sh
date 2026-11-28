#!/bin/sh
# Restart the Waydroid session and container from a clean state.
#
# Waydroid keeps a "tracked session" in its Python process and refuses to
# start a second one ("Already tracking a session") when a session was
# stopped without its processes exiting. Stopping the systemd units, then
# terminating what is left, is what makes a relaunch reliable.

set -eu
# The session belongs to the desktop user, even when this runs as root.
user=${WAYDROID_USER:-${SUDO_USER:-$(id -un)}}
uid=$(id -u "$user")
gid=$(id -g "$user")
runtime=/run/user/$uid
as_user() {
  setpriv --reuid="$uid" --regid="$gid" --clear-groups \
    env XDG_RUNTIME_DIR="$runtime" DBUS_SESSION_BUS_ADDRESS="unix:path=$runtime/bus" "$@"
}
waydroid=$(command -v waydroid)

# The container is a system unit. The desktop user may manage it through a
# polkit rule, so no root is needed when that rule applies; otherwise retry
# under sudo, and say so plainly when neither works.
echo "Stopping the Waydroid session and container"
if ! systemctl stop waydroid-container 2>/dev/null; then
  if [ "$(id -u)" -ne 0 ] && command -v sudo >/dev/null 2>&1; then
    exec sudo -n env WAYDROID_USER="$user" "$0" "$@"
  fi
  echo "Cannot manage waydroid-container; run this as root." >&2
  exit 1
fi
as_user systemctl --user stop waydroid-session >/dev/null 2>&1 || true

# Leftover session, camera, media and sensor processes keep the session
# tracked and the container's binder devices busy.
for _ in $(seq 1 20); do
  pids=$(pgrep -u "$user" -f 'waydroid\.py-wrapped|waydroid-camera|camera-client-events|waydroid-sensord /dev' || true)
  [ -n "$pids" ] || break
  # shellcheck disable=SC2086
  kill $pids 2>/dev/null || true
  sleep 0.5
done
pids=$(pgrep -u "$user" -f 'waydroid\.py-wrapped|waydroid-camera|camera-client-events|waydroid-sensord /dev' || true)
if [ -n "$pids" ]; then
  # shellcheck disable=SC2086
  kill -9 $pids 2>/dev/null || true
fi

echo "Starting the container and session"
systemctl start waydroid-container || {
  echo "Could not start the container; see systemctl status waydroid-container" >&2
  systemctl status waydroid-container --no-pager -n 10 >&2 || true
  exit 1
}
as_user systemctl --user start waydroid-session

for _ in $(seq 1 60); do
  status=$(systemctl is-active waydroid-container 2>/dev/null || true)
  session=$(as_user systemctl --user is-active waydroid-session 2>/dev/null || true)
  if [ "$status" = active ] && [ "$session" = active ] &&
     "$waydroid" status 2>/dev/null | grep -q 'Container:[[:space:]]*RUNNING'; then
    echo "Waydroid is running"
    exit 0
  fi
  sleep 2
done

echo "Waydroid did not come up; last status:" >&2
"$waydroid" status >&2 || true
as_user journalctl --user -u waydroid-session --no-pager -n 20 >&2 || true
exit 1
