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

## Overlapping call displays

Calls keeps an ended call for three seconds so the user can see its final
status. When another call remains, `call-waiting.patch` restores its controls
as soon as the selected call ends. A provider can also remove a call without
sending a final state. In that case the window selects a remaining page if
needed. The selector follows each call's state and uses distinct displays
even when the same caller ID appears twice.

The scrolled stack uses an AdwClamp to keep the original 300-unit control
width centered, including the answer and decline row. Centering the inner
box directly triggered a GTK height warning on short screens. The tests
measure the incoming and restored active pages at 520×980 and 480×360.

The Xvfb test drives the GTK window through decline, hangup during the
100 ms incoming delay, a held call resuming, removal of either call and
matching IDs in a short window. It also feeds a waiting call and rejection
through the ModemManager call wrapper. The local MM patch leaves the subscriber's
network preference intact at startup and stops rejecting additional calls.
A user answering a waiting call asks ModemManager to hold the current call
and accept the waiting one. The Hold slot in the call grid becomes
Swap for one active and one held cellular call on the same modem.
With only a held call left, it becomes Resume. The window checks the target
again on activation and the provider serializes requests. Failure leaves the
original controls available.

The cellular window test starts with the title bar hidden. It replays the
second call becoming active before the first is held, clicks Swap in both
directions and checks Resume after the other call ends. It uses two private
ModemManager proxies and a stub for the audio-mode request.
Swap and Resume never merge callers. A waiting call still requires an explicit answer.

The audio watcher chooses a single active call over a held call. The previous
route has to drain before a new binding can open. Check the network setting
on the actual SIM and try a second incoming call during an ordinary call.
A successful status query alone does not establish delivery, hold support
or two-way speech. Check decline, answer, swap and return separately.

API references: [GTK menus](https://docs.gtk.org/gtk4/class.MenuButton.html) and
[GDBusProxy ownership and caching](https://docs.gtk.org/gio/class.DBusProxy.html).

## Outgoing cellular ringback

The SDX55 ModemManager build exposes two optional, read-only properties
on `org.freedesktop.ModemManager1.Call`. Calls reads both from the D-Bus
cache and works with the stock client library.

* `LocalRingback` requests an immediate tone when the outgoing alert's call
  ID matches a [phone-generated alert](https://github.com/linux-mobile-broadband/libqmi/blob/main/src/libqmi-glib/qmi-enums-voice.h#L870-L882).
* `InactiveSecondCallAudio` covers a second outgoing VoLTE call while
  exactly one other VoLTE call is held. The modem can report network
  alerting throughout ringing without enabling audio in either direction.
  Require a matching, explicit zero direction mask and exclude conferences.
  Wait 2.5 seconds for network audio, then recheck both calls before playing.
  A missing mask never triggers this fallback. This relies on timely modem
  updates and cannot detect an announcement if the modem keeps reporting zero.

The provider repeats the sound theme's `phone-outgoing-calling` event every
five seconds. Source changes are observed even while the state stays alerting.
Network audio, an active conversation, a waiting caller, loss of the origin,
answer or disconnect cancels pending and playing tones. The voice bridge,
microphone and output selection are independent of tone playback.

The provider tests replace only sound output. Check a regular outgoing call
on the earpiece and a headset. Compare Add Call with automatic and manual
hold, including a hangup before answer and an answer during ringing.
Check speech in both directions and listen for any tone after answer.

## Additional cellular controls

The unlocked GNOME Calls window owns these actions. The Phosh lock screen
keeps its existing controls. The modem provider checks the current call
object, other calls on that modem and any pending request at dispatch.

| Modem state | Action | Expected result |
| --- | --- | --- |
| One active VoLTE call with CanSetHeld | Hold | Send SetHeld(true) for the identified call and wait for the held state. |
| One held VoLTE call with CanSetHeld | Resume | Send SetHeld(false) to the same call. |
| One active or held call | Add Call | Open a separate keypad or search contacts. Choosing a number fills the entry. Tap Call to originate the second call on this modem. |
| One active and one held | Swap | Switch the conversation through HoldAndAccept. |
| One active and one held | Merge | Review both participants. Confirm Merge Calls to request JoinMultiparty on the held call. |
| Two active multiparty calls | Manage | Select Separate for a private conversation with that person, or End Call for that participant. |

The additional keypad accepts 5 to 15 digits with an optional leading plus.
Use the ordinary dialer for emergency and short numbers. The in-call Dial Pad
continues to send DTMF. Closing Add Call leaves the original call alone.
The provider relies on the network to hold the first call during origination.
It does not issue a separate hold before dialing. A failed second call may
leave the first held. Check the status and use Resume if needed.

The red end button opens participant controls during a confirmed conference.
The display requires both calls to report membership and waits for the modem
to complete a merge. The first version covers two remote participants.
The provider never requests transfer. Support for Separate and individual
hangup depends on the network exposing addressable call legs.

### Verification

The mm-lifetime test substitutes the transport boundary to check method names,
recipient objects, rejected and duplicate operations, arrival of a waiting call,
stale objects, failed origination and second-call ringback. The call-waiting
test exercises the GTK controls, cancellation and invalidation on a private
bus with fake call objects. Run both through the package check.

On a test phone, confirm a normal call and two-way speech. Check Hold from
both ends, then Resume. Open and cancel Add Call. During another call, dial
a second reachable line and verify that Swap returns speech to each party.
Check a failed or declined second call separately. Only test Merge with two
consenting callers. Check three-way speech, Separate, Swap and ending one
participant before testing a headset change. Keep phone numbers and voice
content out of logs. A successful D-Bus reply cannot establish audibility.
