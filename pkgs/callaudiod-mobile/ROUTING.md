# Call route integration

The shared OnePlus 8 configurations enable the native Pulse lifecycle,
exclusive phone profiles, source mute and route owner. The owner connects
`route-controller.c`, `route-client.c` and the modem watcher to actual CallAudio
requests. Bluetooth discovery, profile leases and paired endpoint preparation
feed the same D-Bus selector in Calls and Phosh's locked call view. The test handset has
physically passed two-way speech on earpiece, speaker and AirPods, including
route changes, mute, volume and consecutive calls. Other headsets and abnormal
hardware recovery still need qualification.

`route-client.c` implements the asynchronous connection to the separately
packaged `oneplus8-voice-route` executor. Its real socket tests run natively in
the package check phase.
It validates the server UID, request serial and resulting phase, allows one
request at a time, and closes on malformed replies, timeout or owner loss.
Callbacks run after packet processing has released its resources. They still
need the controller's epoch/action checks: a completed request can be queued
before a later disconnect invalidates that call. Reconnecting does not prove
that the previous hardware owner drained. A clean release reply or an unsolicited
root-authenticated `drained` event provides that proof. The event includes the
last completed request serial and is accepted only on a bound connection; an
ordinary disconnect still leaves cleanup unknown. Pending commands fail when
the call ends, even if the executor confirms cleanup afterward.

`call-watch.c` tracks `Modem.Voice.Calls`, then creates separate Call proxies
pinned to the current ModemManager unique owner. Call objects are not exposed
by its ObjectManager. One active call is eligible. A confirmed same-modem conference can also
use a single route. Unresolved call state prevents eligibility. Removal, owner replacement and watcher disposal
cancel pending queries; late replies cannot select an old call. The private-bus
fixture uses the actual modem/list/separate-call structure and exercises ringing,
activation, ambiguity, termination and owner replacement. Independent sanitizer
checks also cover delayed replies during removal and disposal. The standalone
`callaudio-call-watch-probe` reads these properties without controlling calls.

The root executor has a supervised service, exact boot/module and real-call
binding, paired cleanup, and a call-length bridge lifetime. Its read-only
qualification, desktop-user socket/invalid-call checks and normal phone/headset
handoffs passed on the test handset. Unknown cleanup remains unavailable; a healthy
connection alone cannot qualify a replacement DSP or prove old PCM closed.

CallAudio owns requested route and mute. A privileged executor owns paired modem
PCM, qualified DSP identity and cleanup. Calls and Phosh must use the same
CallAudio interface, including legacy Speaker/Mute requests. A UI process
exiting must not destroy a connected call's audio owner.

The controller adopts a confirmed native route for an established call. The
adapter binds its epoch to the actual ModemManager call and qualified runtime;
CallAudio's CALL mode alone is insufficient, since SIP can also request it.

The executor contract is sequential:

1. **Quiesce:** inhibit transmit and confirm both previous PCM handles closed.
2. **Prepare:** select the requested route and confirm its replacement source
   and links ready. Keep user microphone samples inhibited until Apply mute,
   even if transport pacing requires an open DSP gate plus software silence.
   A profile-set reply alone is insufficient.
3. **Apply mute:** apply the latest requested mute, then publish the route.
4. **Release:** after hangup and confirmed drain, restore ordinary media.

Each action has a monotonically increasing ticket. Late or duplicate replies
cannot complete another action. A replacement route drains a superseded prepared
route first. Hangup stops new requests while existing work drains. An uncertain
failure remains unavailable: reconnection does not prove old DSP ownership gone.
`cad_route_reset_drained()` requires independent executor proof of cleanup or
fresh hardware qualification; it is never a generic connection callback.

Temporary mixer changes during handoff do not replace mute intent. On a stable
source, external mute changes such as GNOME Sound become requests that also
reach the selected executor. Capture an observation token before issuing its
query and validate the selected source identity in the adapter. The token binds
call epoch, action serial, intent revision and latest query: a delayed read
cannot undo a newer request, including an idempotent explicit mute request.
Physical native mute and headset software mute are
different effects. The Bluetooth adapter must keep transport pacing while
discarding/silencing microphone samples; qualify this before exposing it.

The executor returns completion only after releasing its operation resources.
Schedule the next action in a later main-loop iteration: the existing Pulse
callback runs before its operation is freed and before state publication.
The default-mode Pulse implementation also launches internal unmute/port-reset
operations, which must be serialized or explicitly replaced for this path.

`native-ready.c` now observes the selected native mode/profile, an unambiguous
real source and sink with eligible active ports, then the card again. Mode
requests follow authorized same-mode Speaker changes while pinning each complete
observation to one profile. Speaker requests require the exact selected profile.
The installed Pulse path waits for this observation only on exclusive native
cards with single-duplex HiFi/Voice Call profiles; other cards keep their prior
behavior. Cleanup cancels and detaches pending observations, while endpoint
removal and generation changes reject late success. This observer does not
select Bluetooth profiles, transfer audio or own mute intent.

The separately built `nativeReadyProbe` passthru performs read-only observation
of a given Pulse card. It is not in the phone application closure. The test handset's
actual HiFi card passed with source and sink identities confirmed and no control
changes. This does not qualify a live native/Bluetooth handoff.

Remaining qualification includes direct hangup with Bluetooth still selected,
same-call audio-server loss/recovery, longer idle power measurements and actual
abnormal modem recovery. Backend capabilities must be observed, not inferred
from a paired device or from these tests.

## Native owner

The package now includes `route-owner.c` and the manager/Pulse adapter. Activation
requires the explicit `routeExecutor` package option, tied to the OnePlus 8
executor service option and enabled in both ordinary phone configurations.
Legacy Speaker/Mute requests use the controller and actual modem lease;
confirmed cleanup precedes DEFAULT mode. Systems without this option keep their
prior path. The D-Bus route interface below connects Bluetooth preparation to
the owner and shared graphical selector.

Owner/actual-manager D-Bus cases and extracted production Pulse cleanup/query
cases cover overlapping requests, delayed native completion, hangup, unknown
executor loss, cleanup receipts, stale mute observations, call-list discovery
and rejected default-mode recovery. A call-list observation epoch is not a call
identity: unresolved unrelated waiting-call state pauses new actions without
ending the established binding. Rejected calls retain their owner/path identity
so later observations cannot cause an automatic retry loop.

The kernel prerequisite in Mobile NixOS `1e893c1e` provides an independent
`VoiceMMode1 Capture Inhibit Switch`. The driver composes it with user mute
under the voice-path lock and replays it before startup. Actual-source tests
cover UCM-style switch restoration, path recreation, and lost acknowledgments.
A failed write is not proof of DSP silence, regardless of cached readback.

The candidate executor asserts this hold before native restoration and keeps
it through profile replacement and selected-source mute. It releases the hold
only after the ordinary user gate is applied. Headset preparation isolates the
phone microphone while held, closes the ordinary gate, then releases the hold
so the software-muted paired bridge can establish its required TX pacing.
Cleanup requires acknowledged inhibition and paired close before restoring
native controls; it releases the hold with the ordinary gate still closed.
Owned DEFAULT omits the legacy eager unmute, which could otherwise reopen the
microphone before the old voice profile disappears.

Initial route confirmation is read-only and rejects a mismatched profile.
Adoption waits for pre-existing source queries to drain, then refreshes the
observed native mute baseline after binding. A new call requests unmuted;
cleanup and profile initialization can close the source without expressing a
user request. The normal source/executor transaction applies any difference
between the baseline and the requested state. Query removal notifies the owner
again; hangup can release the binding while it waits.

Explicit MuteMic requests are retained for the current call, including dialing
before the owner adopts ACTIVE audio. They are keyed by ModemManager's unique
owner, object path and a serial allocated for each listed call incarnation.
The watcher exposes this separate identity without granting PCM authority:
only its existing resolved, sole ACTIVE selection can bind the executor.
Termination, removal or owner/path replacement invalidates the saved intent;
idle source mute and late profile observations never seed the next call.
One active call takes precedence over a waiting peer when attributing an early
explicit request; otherwise a unique listed nonterminated call is required.
Stable in-call source observations still update intent through the existing
query tokens. Route changes and headset fallback preserve that intent.
Before adoption finishes, a direct GNOME Sound source change is indistinguishable
from profile initialization and is not retained as intent; use the call's
explicit MuteMic control in that interval.

Owner and actual-manager D-Bus tests exercise the early request and delayed
publication boundary, muted startup snapshots, consecutive calls, and identity
replacement. The private-bus watcher test covers ringing, held, terminated and
reused paths separately from ACTIVE eligibility. These source-level checks complement the test handset's physical acceptance of the
new-call unmuted policy and intentional mute preservation during route changes.

**Not yet physically qualified:** ongoing-call recovery after an audio-server
outage, direct Bluetooth-selected hangup, other headset transports and abnormal
modem hardware recovery. Native builds and deterministic fixtures do not prove
these cases on a phone.

## Audio-server recovery

Call output volume is remembered in `org.mobian-project.CallAudio`'s
`call-volume` preference, in PulseAudio volume units. The initial default is
25 percent; the shared Nix option
`mobile.oneplus8.telephony.defaultCallVolume` changes that default without
locking the user's choice. Stable in-call volume changes survive hangup,
audio-provider replacement and daemon restart. Ringtone attenuation remains
25 percent, and restoring the pre-call media volume does not overwrite the
remembered call level. Call mute remains a separate per-call choice.

An audio-server disconnect does not terminate the modem call. After a positive
executor release or authenticated drain event, the owner keeps that call's
ModemManager owner/path/incarnation and latest mute/native-route intent in a
reconnect wait. Uncertain cleanup never permits rebind. Hangup or replacement
call identity ends the wait; unrelated unresolved call-list observations merely
pause it.

If the executor socket is temporarily unavailable after proven cleanup, the
owner retains the wait instead of switching the live call to media mode. It
attempts a connection at most 30 times, with one second between retries. Each
successful connection must still bind the exact call and qualified runtime.
Hangup, identity loss and disposal cancel the timer. Exhaustion leaves audio
unavailable and fails pending controls; a later audio-provider replacement can
start a new bounded window without losing the latest native route or mute.

When fresh native endpoints appear, the owner rebinds the same live call,
quiesces and restores the native controls with transmit inhibited. A replacement
server may start in HiFi: VoiceCall selection and fresh endpoint qualification
then run under that inhibit. Native route and source mute apply before the root
executor releases the hold. A provider that fails mode qualification receives
one attempt per loss cycle, avoiding a profile-write loop. Headset leases drain
before recovery falls back to the retained native phone route; stale Bluetooth
endpoint identities are never reused.

The actual-C owner/manager and extracted Pulse cleanup fixtures cover provider
loss, HiFi/VoiceCall return, latest route/mute intent, admission-time loss,
autonomous drain, uncertain release, changed call/provider identity and hangup
during restoration. Live same-call recovery remains a separate qualification.

## Bluetooth adapter candidate

`headset.c` discovers connected BlueZ cards with available single-duplex
profiles. It follows advertised codec priorities, including higher-priority
LC3 profiles when available, without AirPods-specific policy. A paired device
or an A2DP-only card is not reported as a call route. This is capability
discovery, not evidence that every advertised transport works on the modem.

Preparation pins the Pulse connection, card identity and PipeWire object
serial. It checks the captured prior profile before selecting the headset
profile, waits for the real source and sink, verifies their common BlueZ
device and serials, then rechecks the card. The caller receives copied endpoint
properties for the existing root executor's serial-based target validation.
Profile preparation changes no defaults, microphone mute or volumes. Its caller
must first inhibit modem transmit and drain old PCM, and retain the lease until
PCM teardown and profile restoration are established. The separate source-mute
operation rechecks the selected source's card and serial before mirroring intent.

The lease tracks original, submitted, acknowledged and observed profile states.
Cancellation does not retract a server-side profile command. A lost write ACK
therefore leaves the lease uncertain, and a later read of the original profile
cannot clear that state. An acknowledged but unobserved application also waits
for the target to appear before restoration can proceed. Restoration waits for
its own acknowledged profile to appear, preserves unrelated newer choices and
never overwrites a choice made outside an unused lease. Timeouts remain errors.

Adapter cases cover discovery, codec priority, paired endpoint identity, stale
snapshots, cancellation before and after ACK, late replies, overlap, restoration
publication delay/failure, and source-mute identity/cancellation. The native readiness
fixture additionally checks ownership of transient Pulse metadata. A separately
built read-only `callaudio-headset-probe` reports only eligible counts and codec
profiles; it is not included in the phone application closure.

## Route API and ownership

New calls use the earpiece when the selected media output is the phone. A
selected eligible Bluetooth headset still takes precedence; choosing Speaker
or another route during the call remains explicit user intent. A held call
retains its exact modem owner, call serial, audio lease, route and mute intent
through resume. Termination or removal releases that lease even while held.
Two held calls remain ambiguous. Multiple active calls share a single route
only when every active member reports Multiparty on the same modem. Keep
the existing route owner if present, otherwise pick a stable surviving path.
Partial membership updates must never select a second audio stream.

`AvailableRoutes` is an array of `(id, label)` pairs. `SelectedRoute` is the
confirmed route ID, or an empty string during switching/unavailability.
`SelectRoute(id)` returns success only after endpoint preparation and mute apply.
IDs are `earpiece`, `speaker` and `bluetooth:<PipeWire object serial>`; Bluetooth
IDs are valid only for the current service/audio-server lifetime. An empty
capability list leaves existing UI paths available without claiming route support.

The owner refreshes discovery on audio-server and card events. A failed list
query is not evidence that a working headset vanished. Endpoint removal requests
paired teardown before restoring phone audio. A superseded preparation restores
its profile lease without opening obsolete modem PCM. Failed or cancelled
profile writes retain uncertainty; blocks include the card name and object serial
and survive a mere Pulse reconnection. Reconnection is not proof that a pending
server-side write has drained. A card with unresolved profile writes remains
unavailable until an independently clean lifecycle is established.

During a call, the owner retains the latest GNOME output selection while an
existing transaction is busy. It applies that choice after endpoint and mute
acknowledgements, and checks it again when headset discovery finishes. An older
output write cannot erase the deferred choice. A newer explicit route selection
in Calls supersedes it; hangup, call replacement and audio-server replacement
prevent the old choice from controlling a new lifecycle. The owner regressions
cover delayed discovery, changes during mute/output writes, explicit selection
and hangup before discovery.

Bluetooth mute silences the root-owned bridge first, then mirrors Pulse source
mute. Unmute reverses that order. It never closes the modem clock gate while
Bluetooth requires transmit pacing. GNOME Sound changes are observed only on the
confirmed selected source, with the same revision protection as native input.

When the active Bluetooth card or either duplex endpoint disappears, the
owner drops its cached selection and offers the phone outputs. The same rule
applies when the executor independently reports both streams closed. A stale
media default or delayed card listing cannot select the headset again. A new
selection can use a rediscovered, eligible card. A late desktop callback for
the lost path yields to quiesce before any further audio setup or transmit
release. A card or microphone can already be gone when its lookup or mute
write completes, before Pulse reports removal. A missing or replaced device
triggers the same recovery. If the profile write reports a missing card
or profile, recover phone audio but keep the uncertain headset lease
blocked. Other errors still fail the operation. Failed executor operations
still require verified cleanup.

An unsolicited positive executor drain can recover once per call: restore the
headset profile, bind the same live call through fresh runtime qualification,
then quiesce and restore the requested phone route and mute. Unresolved unrelated
call discovery pauses this recovery; explicit hangup or confirmed identity loss
ends it. Unknown socket loss cannot authorize recovery. The real owner/client
socket test verifies request framing and serials, including empty dictionaries
for parameterless commands; deferred mocks alone had missed this boundary.

No advertised codec, D-Bus success in a fixture or profile acknowledgement
proves live two-way speech. Keep physical qualification specific to the tested
headset, routes and lifecycle; the AirPods result does not certify every
advertised codec or transport.
