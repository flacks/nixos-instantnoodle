# Android Call Audio

This optional Phosh launcher picks audio routes for a live Waydroid
communication session. The Android 13 guest in our tests offered only
Speaker even when Linux was already sending the call to Bluetooth.
The picker runs on Linux alongside Signal. Signal's menu is unchanged.

| Picker row | Playback | Microphone |
| --- | --- | --- |
| Bluetooth | Selected Bluetooth device | Phone |
| Hands-free | Selected Bluetooth device | Same Bluetooth device |
| Speaker | OnePlus loudspeaker | Phone |

Keep the window open across calls. Its checkmark follows active links.
A hands-free check also requires a running hardware input on the same card.
Only tapping a route changes the selection. A new call follows the usual
system policy until you choose a route. Tap Refresh to reconnect if the
audio service restarts.

Speaker can play speech aloud.
Start at low volume, away from your ear, in a private space.

## Development setup

Build with `nix build .#waydroid-call-route` at the repository root.
The output contains a launcher and an inactive WirePlumber 0.5 policy
under `share/waydroid-call-route`. No phone profile enables either.
For a controlled test, prepend that directory to the user WirePlumber
service's existing XDG_DATA_DIRS. Preserve the installed search paths.
Check the effective override order, restart WirePlumber while idle and
verify the missing-device guard with a silent test stream before placing
a call. Remove the override and restore WirePlumber while idle afterward.

The picker runs as the desktop user. The existing operator environment
needs noninteractive access to check LXC state and read Android's actual
audio mode via dumpsys. No privilege changes are installed. The only
stdout used from the Android check is the mode line. No audio is recorded.
A permanent build should expose a narrowly scoped mode check to the UI.

While the window is open, a user-level `pw-dump -mN` monitor coalesces
graph changes into read-only checks. Only a candidate Android stream pair
triggers a guest mode check. The picker repeats that check after four
seconds while both streams exist because an Android mode transition may
leave the graph unchanged. Closing the window stops the monitor and timer.

## Policy and limits

The controller requires communication mode and exactly one Waydroid ALSA
playback and capture pair. On each request it rechecks the live node IDs
and object serials. It won't change global defaults or override a saved
target. It guards playback before requesting a headset microphone and
selects the phone microphone before allowing loudspeaker output.

The client writes a per-node string under `waydroid.call.route` on default
metadata. Its format is `stream-serial:kind:target-serial`. The policy
matches the stream, resolves the endpoint and acknowledges the same string
under `waydroid.call.accepted`. The client checks the actual links too.

If the target disappears before WirePlumber resolves it, the policy
keeps that stream unlinked and reports the exact request under
`waydroid.call.unresolved`. The picker clears its checkmark and lets you
choose again. A replacement device needs a fresh tap because the original
device identity was never established. An unlinked stream without a
matching response keeps the controls disabled. A later request or removal
of the route clears the old response.

- `bluetooth` retains the BlueZ device identity across profile changes.
- `headset` targets the matching BlueZ microphone loopback.
- `phone` selects the built-in Mic1 input.
- `speaker` selects the OnePlus HiFi speaker only on explicit request.

Missing or ambiguous selected endpoints leave the stream unlinked. The
guard cannot prevent controller resets. Changes take effect one stream
at a time. If a switch fails midway, check the current devices before
continuing. Closing the picker leaves the selection on those streams.
Removing a key releases its guard and allows normal fallback. Stream
teardown removes the selection. Newly created streams follow normal
policy until explicitly selected. Android can mix apps on a shared
stream. These settings cannot isolate a single Android app or follow
a call across a guest restart. Earpiece audio needs separate hardware
and gain qualification.

## Tests

Run `python3 -B -m unittest` for routing fixtures. Run `bash test.sh` with
WirePlumber 0.5.21, PipeWire 1.6.12, dbus-run-session, jq and coreutils.
This creates a private session with only synthetic audio devices. The
test watches link changes through profile replacement, competing targets,
mic loss, release and stream reuse. The GTK test removes a device between
the tap and policy lookup and verifies recovery through an explicit retry.
It also exercises automatic updates on device loss, guest mode changes,
hangup and a second call without writing another route. Run it in this
directory with a test display and an absolute path to the built output in PKG.

```sh
PAIR_PYTHON="$(command -v python3)" PICKER_TEST="$PKG/libexec/test/python" bash test.sh
```

For manual testing set PICKER_MODE to `--interactive`. Use an absolute
Wayland socket path because the test isolates the runtime directory.
