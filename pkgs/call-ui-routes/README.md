# Shared call route selector

Calls embeds libcall-ui 0.2.1 (GTK4); Phosh embeds 0.1.5 (GTK3).
Both compile the same private GIO model and small GTK adapter. The existing
Speaker toggle is retained for a daemon without route capabilities.

The menu uses CallAudio's session-bus `AvailableRoutes`, `SelectedRoute` and
asynchronous `SelectRoute`. Selection is confirmed only by the property, never
optimistically by a tap or method reply. During switching, hangup, unavailable
routes or daemon loss, the action is disabled. Once a call has used managed
routes, temporary loss of capabilities does not expose the legacy toggle as
another writer. Replacing the call resets its model epoch.

A proxy is pinned to the daemon's unique bus owner. Old asynchronous results
cannot alter a replacement daemon/call, and requests use weak object references.
Closing a widget cancels observation only: the service continues to own audio
and teardown. The UI never writes ALSA/Pulse controls or launches a helper.

The adapter retains the upstream circular control layout and provides a native
popover menu with radio selection, route icon, accessible name, current route,
switching and retry status. Both views use an arrow-free route button.

Both call views keep “Call held” alongside the elapsed duration for the entire
held interval. Timer ticks update the duration without erasing the state; resume
returns to duration alone, and hangup retains the normal disconnected status.

Mute follows CallAudio's `MicState`, with no additional command when rendering
an external change. Its checked style, icon and visible label distinguish mute
from keyboard/touch focus, including Phosh's later GTK3 theme provider. Pending,
unavailable and failed commands have visible feedback. CallAudio may publish
its requested state before applying it, so the property alone is not proof of
hardware silence; a failed request displays “Try again” rather than “Muted”.

`prepare.py` applies checked, single-occurrence changes to either pinned source.
It leaves the original Speaker callback in place, replaces the Mute callback
with the shared model, updates the call lifecycle,
and registers the private sources and translations. The Nix wrapper preserves
the package's upstream `override` interface and the existing fingerprint/GVC
wrappers. Tests add no installed programs or runtime dependencies.

Verification includes real private-session-bus requests, delayed publication,
rejection, daemon replacement, destruction with a pending method, changed call
identity and unknown route IDs. Both actual libcall-ui templates build and their
widget construction/destruction checks run under a virtual display. Native ARM
Calls/Phosh package checks must also pass. These checks do not establish physical
speech, headset-disconnect recovery or kernel mute-hold behavior: those require
the complete opt-in route-executor image and a listening test.

Calls also applies `mm-object-lifetime.patch`: retained calls and ModemManager
proxies must stop notifying an origin or call after that target is disposed.
Removed calls disconnect their origin even when it is still alive. The
`mm-lifetime` regression compiles the real provider implementations and emits
late notifications with retained objects; no modem, call or network is needed.
This patch and test apply only to Calls, leaving the Phosh package unchanged.

The Calls-only `call-waiting.patch` keeps a surviving call visible after the
selected page is removed, handles repeated caller IDs, updates held and active
labels, and lets controls scroll on short displays. The `call-waiting` test
drives the actual window with two mock calls under Xvfb. It covers decline,
answer with hold and resume, ending the background call, and a short window
with matching caller IDs. Real call waiting and audio handoff still need a
two-call check on the phone.

API references: [GTK menus](https://docs.gtk.org/gtk4/class.MenuButton.html) and
[GDBusProxy ownership and caching](https://docs.gtk.org/gio/class.DBusProxy.html).
