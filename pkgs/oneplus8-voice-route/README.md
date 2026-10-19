# Call-bound audio executor

This root service provides a private hardware execution boundary for CallAudio.
It is opt-in and not yet connected to the installed CallAudio daemon or Calls UI.
It never dials, answers, changes a subscription, or chooses a route on its own.
The paired transfer process ends with its controller or real modem call; it is
not limited to the old diagnostic duration. No samples or destinations are saved.

The configured desktop user owns the mode 0600 packet socket at
`/run/oneplus8-voice-route/control`. SO_PEERCRED also checks that UID. Its parent
directory and state remain root-owned. The service resolves the user's UID at
startup; it does not require a fixed UID or a new group in the desktop session.
Only CallAudio should own this connection. A dialer window is not the owner.
The bridge control socket is a separate anonymous inherited socket pair.

Every packet is a JSON object with increasing integer `serial`, `operation`,
and exactly that operation's fields. Wait for its reply before another request:

- `bind`, with a ModemManager `call` object path: require an active real call,
  verified PCM modules, current boot, AudioPD and continuous voice service.
  Pin the ModemManager unique owner and voice service invocation.
- `quiesce`: silence and close the paired bridge and leave native TX muted.
- `prepare`, with PipeWire node serial strings `source` and `sink`: validate
  the same duplex Bluetooth device, isolate phone microphones/speakers, and
  wait for paired PCM readiness. The new stream is software-muted.
- `mute`, with boolean `muted`: apply software mute to Bluetooth while keeping
  its DSP transport paced, or use the native TX mute on the phone route.
- `restore`: after quiesce, restore isolated native controls. TX stays muted;
  CallAudio must select and verify its native Pulse profile before applying mute.
- `release`: drain and restore the native controls, then close the binding.

Replies include the request serial, success and executor phase. A failed request
closes the connection after cleanup; it cannot implicitly create another call.
Controller loss, call termination or runtime replacement drains the pair. Failed
close proof quarantines the service instead of enabling the phone microphone
under possibly live headset PCM. An uncertain dirty state prevents restart.
After successful asynchronous cleanup, a still-connected owner receives
`{"event":"drained","serial":<last completed request>}`. A normal `release`
reply already proves cleanup and needs no extra event. Failed cleanup never
emits a receipt; connection loss alone proves nothing about DSP ownership.
Explicit call mute intent remains CallAudio's responsibility. Cleanup leaves TX
muted; CallAudio must restore requested state only after a verified new route.

The service preserves the first native mixer snapshot across repeated headset
preparations and does not overwrite a newer external mixer choice on restoration.
Readback, both successful PCM close results and independent ALSA closed status
are required. SIGKILL recovery and long-call clock drift remain hardware
qualification work; service supervision is not proof of remote DSP teardown.

Tests exercise actual session and socket dispatch, call/runtime replacement,
replayed commands, invalid peers, controller disconnect, failed pair-close and
restoration ownership. Hardware operations use fakes for failures; no test here
claims a real Bluetooth call or physical microphone silence. The opt-in service
still needs CallAudio integration, native source readiness and user selection.
