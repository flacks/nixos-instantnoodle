# Paired PipeWire call qualification

This paired transfer client defaults to a bounded development run. A supervised
route executor can use `--serve` to keep it running for the bound call, rather
than a diagnostic time limit. That mode requires the inherited control socket
and a real call; it cannot be combined with local qualification or `--seconds`.
It does not choose the Bluetooth call policy.
It owns both `hw:Q6Voice,0` handles and two explicitly targeted PipeWire streams.
PipeWire resamples headset audio to/from mono S16LE at 16 kHz. Samples pass only
through process memory and anonymous pipes; neither audio nor phone numbers are
written or logged. Run under a service with `LimitCORE=0` and bounded shutdown.
Diagnostic runs additionally need a finite service timeout.

The caller must qualify the exact boot, kernel, registered tap definitions and
exclusive voice owner before use. The client checks the booted kernel, armed
endpoint and active ModemManager call. It does not change DSP topologies, dial,
answer, select a headset profile or alter the ordinary handset route. Those
operations belong to the outer qualification transaction, which also restores
the original selectors after the call and PCM pair have drained.

Only a source and sink belonging to the same Bluetooth device are accepted.
WirePlumber’s microphone loopback is associated through the shared device ID;
the playback peer must explicitly identify its BlueZ API.
Their object serials are pinned, with moving, reconnect and fallback disabled.
The client checks actual links and stops the pair if either target disappears,
the call ends, a stream exits, PCM reports an error or a transfer queue exceeds
250 ms. Graph and D-Bus checks run separately from the PCM loop. Stop/error closes
both PCM directions before terminating both PipeWire children. It never performs
independent ALSA recovery on one side of the shared DSP owner.

The prototype requires root for the endpoint's read-protected arm parameter;
`XDG_RUNTIME_DIR` must identify the intended user's PipeWire server. The bounded
`--local-session --qualification` fixture is restricted to two explicitly named
null sinks. It must be run with the ordinary opener reserved and no carrier call.
The fixture primes the silent playback pipe because it has no network RX.
Fixture bytes are counted separately from modem RX.

Exit success requires real throughput and verified links, not merely an elapsed
interval. Local qualification requires PipeWire capture reaching modem TX;
active-call qualification requires all four transfer boundaries near 16 kHz.
Underrun silence never counts as supplied microphone frames. Deliberate mute
counts as transport pacing, with a separate muted-frame counter. Aggregate counts
are the only output. Focused checks cover short transfers, bounded queues,
failed-stop peer cleanup, hung children, target isolation and the success gate.

An explicitly selected headset call may use `--unmute-transmit`. Before opening
the modem TX gate, the caller must isolate the phone microphone with
`TX DMIC MUX0=ZERO`. The client verifies that isolation, the connected call and both
exclusive PipeWire links before unmuting. It changes only the raw TX mute control,
preserves a later external mute, and restores an initially muted gate before
closing the PCM pair. Route inspection cannot open the gate after its pending
work has been cancelled and joined during teardown. `--ready-fd` sends one byte
through an inherited pipe only after the paired route and gate are ready.
ModemManager's Held state retains the connected session through hold/resume;
ringing, waiting, termination and unknown states do not authorize PCM transfer.
The playback pipe receives a separate silent prefill so its link can be verified
before modem PCM preparation. For an explicitly unmuted call, the verified gate
opens before preparing the DSP pair. This is an initialization boundary;
an unmuted call still stalled when `ZERO` powered down the native TX decimator.
Gate ordering alone does not establish DSP pacing. Pending expected links may settle
within eight seconds; links to an unintended node fail immediately. Periodic
checks remain strict after startup.
During startup the client drains and discards headset capture until that
readiness check completes. This prevents early speech from filling the queue
while modem TX is still paused behind the handoff mute. Discarded startup bytes
are counted separately; they are never replayed after unmuting.
TX throughput uses the interval after readiness and excludes those discarded
bytes, so link setup time cannot make a healthy steady stream fail qualification.

The optional `--control-fd` accepts an inherited anonymous Unix SEQPACKET socket
for software microphone mute. The controlled route starts muted and keeps the
DSP TX gate open for pacing. The parent sends one JSON packet such as
`{"serial":1,"muted":false}` and waits for the identical acknowledgement before
sending another; serials must increase. The PCM loop handles requests after
route readiness. It clears pending application samples and drains the capture
pipe before acknowledging a mute change. Muted capture is discarded while
zero-valued frames continue to the modem. Unmute never replays that discarded
speech. Capture-byte alignment is preserved across partial S16 samples and
startup/control drains. An invalid, stale, oversized or disconnected control stops the paired
route, as does acknowledgement backpressure. No filesystem control socket is
created. Local null-sink qualification can also use this interface.

The acknowledgement marks the application sample boundary, not instantaneous
silence at the remote phone: already submitted DSP/network samples can still
drain. Aggregate counters distinguish deliberately muted frames from underrun
silence. Deliberate silence counts as transport pacing; it does not qualify
audible speech. The real transfer-loop fixture covers mute transitions without
changing the DSP gate. Hardware listening and the permanent route executor are
still separate qualification steps. Calls/CallAudio must direct mute to this
owner rather than also muting the DSP gate while Bluetooth is selected.

`routing.py` supplies explicit earpiece, speaker and Bluetooth handoff policy.
Its hardware adapter must stop both headset PCM directions before restoring
phone audio, preserve requested mute across errors, and acknowledge a route only
after it is ready. Headset profile selection honors PipeWire's advertised
available duplex profiles and codec priorities, including LC3. It does not select
devices by brand or force mSBC. LE Audio transport qualification and a permanent
hardware adapter remain separate work.

This client uses `pw-cat` as a development adapter. Its pipe playback can block
until input arrives and require a bounded kill on shutdown. Long-call clock drift,
TX replacement versus mixing, RX tap position, microphone mute/gain, received
volume, headset disconnect fallback, reconnect and DSP reset remain separate
qualification requirements. Do not enable automatic Bluetooth calls based on
this client alone.
