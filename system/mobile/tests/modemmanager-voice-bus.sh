#!/usr/bin/env bash
# Run as an ordinary user against an installed package (any architecture).
# Only the package's policy is loaded. The service is an empty echo responder.
set -euo pipefail
if (( EUID == 0 )); then
    echo "Run as a non-root caller. Root has separate ModemManager permissions." >&2
    exit 77
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
name=org.freedesktop.ModemManager1
cp "${1:?pass the ModemManager output directory}/share/dbus-1/system.d/$name.conf" "$work/service.conf"
cat >"$work/bus.conf" <<EOF
<busconfig>
  <type>session</type>
  <listen>unix:tmpdir=/tmp</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow user="*"/>
    <allow own="$name"/>
    <allow send_destination="org.freedesktop.DBus"/>
    <allow receive_sender="*"/>
    <allow send_requested_reply="true" send_type="method_return"/>
    <allow send_requested_reply="true" send_type="error"/>
  </policy>
  <include>service.conf</include>
</busconfig>
EOF

timeout 10 dbus-run-session --config-file="$work/bus.conf" -- bash -seu -- "$name" <<'PRIVATE'
    name=$1
    dbus-test-tool echo --session --name="$name" &
    pid=$!
    trap 'kill "$pid" 2>/dev/null || true' EXIT
    for _ in {1..50}; do
        if dbus-send --session --print-reply --dest=org.freedesktop.DBus \
            /org/freedesktop/DBus org.freedesktop.DBus.NameHasOwner string:"$name" |
            grep -Fq "boolean true"; then
            break
        fi
        sleep 0.05
    done

    request() {
        dbus-send --session --print-reply --reply-timeout=1500 --dest="$name" \
            /org/freedesktop/ModemManager1/Call/99 "$name.Call.$1" "${@:2}" >/dev/null
    }

    for method in JoinMultiparty LeaveMultiparty Hangup; do
        request "$method"
    done
    request SetHeld boolean:true
    request SetHeld boolean:false
    if error=$(request UnlistedTestMethod 2>&1); then
        echo "Unexpected access to an unlisted call method" >&2
        exit 1
    fi
    grep -Fq org.freedesktop.DBus.Error.AccessDenied <<<"$error"
PRIVATE
echo "Private bus allowed Hold, Resume and participant controls and rejected an unlisted method"
