# Phosh wvkbd integration

The adapter implements Phosh's `sm.puri.OSK0` visibility interface and translates
Wayland input-method activation into keyboard show/hide requests. It never uses
the surrounding text supplied by the protocol, and does not log typed text.

Use both `--keyboard` and `--input-method-monitor` for automatic opening. Phoc
needs text-input activation to raise an `osk` layer-shell surface above its shell
prompts. Manual D-Bus control alone cannot supply this focus information.

The shared phone configuration includes `phosh-osk-entry-focus.patch`. GTK3 can
recurse while changing the input module of a focused entry, as Phosh does when
switching between the lock-screen PIN keypad and full keyboard. The patch drops
entry focus before replacing its input module, then restores focus and selection.
The Wayland regression in `system/mobile/tests/phosh-entry-im-test.nix` runs the
actual patched helper with GTK3, a headless Phoc and an input-method monitor.

Each activation is meaningful, including a new activation while already active:
it reopens a manually dismissed keyboard when the user returns to text input.
An input-method `done` containing no activation change must not reopen it.
The package checks these real C callbacks as well as D-Bus control, process
startup and monitor recovery.

## Typing feedback preferences

The shared OnePlus 8 configuration packages the desktop-enabled wvkbd fork and
exposes **Key previews** and **Vibrate on keypress** in Mobile Settings → On
Screen Keyboard. These bind the fork's `org.wvkbd` GSettings keys live. Previews
start enabled and haptics disabled; the user's selections are not locked. The
pressed-key highlight is independent of the preview. Haptics use feedbackd's
normal strength and silent-mode policy without exposing key text or keycodes.

Feedback is handled inside the keyboard's event loop, not its stdout stream or
the visibility adapter. The existing `Restart=always` OSK supervision and
input-method/manual-toggle ownership remain unchanged. An unavailable or stalled
feedback service cannot block input, and reconnecting it requires no OSK restart.

## Keyboard visibility after locking

The keyboard must keep handling visibility signals even if the compositor
answers a configure for an already dismissed surface. A parent flake that
supplies its own wvkbd input must include the Wayland polling fix
(`55065b7`) and the rotation fix (`51e7739`).

Run `nix build .#checks.x86_64-linux.phosh-keyboard-visibility` to exercise
the phone keyboard and adapter inside a private Phoc session. The test moves
from an app entry with the keyboard open to a simulated lock overlay, then
requests, dismisses and reopens the keyboard. It checks the rendered lower
part of the screen and the D-Bus property in portrait and both landscape
rotations. The separate manual request checks the interface used by the
bottom bar. A fourth session rotates a visible keyboard through both landscape
orientations and back to portrait, checking for unfinished Phoc layout
transactions. The physical gesture still needs an on-device check.
