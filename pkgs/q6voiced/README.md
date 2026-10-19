# Q6 voice call trial

This packages postmarketOS q6voiced 0.3.1 for the phone's pinned package set.
The patches prepare the hostless PCM during incoming ringing, before answer,
and restrict ModemManager signal matching to its bus owner. ModemManager sets
initial ringing before exporting an incoming call, so the helper also reads
the State property on CallAdded. This bounded query ignores removed calls and
malformed replies; it does not read the remote number.

The package is not enabled in the normal phone configurations. It requires the
experimental voice kernel, a discovered VoiceMMode1 PCM, and explicit ALSA
routes. The first qualification uses the already tested speaker/microphone
paths, one call at a time, with no call active when the helper starts. It never
dials, answers, or sends messages.

Call objects are tracked independently, including held and waiting calls.
Removing or ending one call does not close another call's audio. The daemon
tracks each backend's unique D-Bus owner, clears its calls on ownership loss,
and rejects stale or foreign senders. A bounded retry handles a desktop route
that is still being enabled when the modem announces the call.

On startup and after a ModemManager owner or object appears, the helper reads
the existing Voice Calls paths and queries their states. Only call paths and states are consumed from the inventory;
subscriber numbers are not logged. It handles ModemManager CallDeleted and
oFono CallRemoved separately. Calls already present when oFono starts remain
unimplemented. Complete UCM/callaudiod routing, including earpiece and Bluetooth,
before permanent service integration. A successful PCM initialization does not establish working
calls or speech.

The package's native build check exercises the real D-Bus handler with
CallAdded, StateChanged and mocked property transport/PCM operations. It
covers 100 incoming, declined, outgoing, duplicate, removed-call, timeout and
malformed-response cycles. The previous StateChanged-only patch fails the
incoming object-creation case. This proves the event handling, not successful
calls on the device.

A second check runs the real main loop on a private D-Bus daemon, stubbing only
ALSA hardware operations. It covers repeated and overlapping calls, held
calls, removal, modem-service ownership replacement, foreign senders and
bus-disconnect cleanup. It also starts with a pre-existing call, checks the
live ModemManager CallDeleted contract, and exercises a signal queued during
synchronous object discovery. The test dependencies are build-only.

`--wake-lease PATH` optionally owns a phone mailbox's expiring wake vote.
It renews a 30-second lease before PCM setup and every ten seconds while at
least one call remains, then requests expiry after the final PCM closes.
A failed lease stops the daemon. SIGTERM/SIGINT close sessions cleanly;
abrupt termination is covered by the kernel's lease expiry. Native checks
exercise overlap, renewal, release ordering and rejected renewals. Other
platforms can omit the option.
