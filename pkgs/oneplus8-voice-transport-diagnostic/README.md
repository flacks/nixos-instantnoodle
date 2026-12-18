# OnePlus 8 voice transport diagnostics

Hardware results below distinguish two OnePlus 8 test handsets as unit A and unit B.
These relay tools support bounded diagnostics and the qualified continuous
calling service. They preserve the transport that carried native outgoing
and incoming two-way speech on unit B on October 4, 2026. Answering and hangup were
performed in GNOME Calls. The qualified route uses the loudspeakers.

The notifier relay advertises only to the external modem gateway and
forwards its allowlisted requests to the real ADSP audio notifier. It
forwards actual UP/DOWN states without manufacturing readiness. The APR
relay carries packets unchanged between the modem and ADSP; its output
contains header metadata, not payloads or audio.

The APR relay discovers the unique service 4101, version 2, instance 0 on
the ADSP node. Its allocated port differs between boots and devices: unit B
reported port 9 and unit A port 10. The relay pins the discovered address
for its lifetime. A different node, duplicate service, invalid port,
withdrawal or replacement fails closed rather than rerouting live speech.

Prerequisites include the matching `qrtr-direct-announce` diagnostic with
`namedData = true`, this boot's successful synthetic wire qualification,
the real notifier probe, and the separately qualified voice mailbox,
AudioPD libraries, calibration and mixer route. `ONEPLUS8_EXPECTED_BOOT`
must match the running boot. The tools retain their reviewed OnePlus 8
endpoint checks and proof paths under `/run`; they are not general QRTR
routing tools. The package contains no firmware or calibration data.

The 100-byte modem transport greeting is special: only its marker and
source-domain fields are initialized. A fresh allocation happened to
contain zero header fields, but a repeated announcement reused a buffer
with apparent APR fields `0x81` and size 68. The stock ADSP checks marker
`0x12345678` before ordinary APR framing. The parser consequently checks
the greeting's fixed length, marker and bounded domain without treating
its residual bytes as ordinary APR length/version fields. Normal APR
packets retain independent length, version and domain validation.

By default, each relay expires after ten minutes. The `--serve` mode remains
available on the qualified current boot without a timer. It requires
`--qualification` pointing to the runtime's root-owned current-boot manifest.
The relay verifies the running kernel, QRTR module identity, AudioPD process
and invocation, and mailbox validity before opening transport. Manual wire
and notifier receipts are required only for the bounded diagnostic mode;
normal startup does not depend on files left by an earlier test. The parent
runtime verifies the complete module set and queries real AudioPD UP before
starting either relay. It subscribes to
the actual ADSP notifier/APR and modem voice service announcements before
advertising. Withdrawal or endpoint replacement stops it; mailbox or
calibration invalidation also stops it. It does not attempt processor reset
recovery or reuse old firmware DMA. Histories are bounded rings, notifier
transactions have a five-second deadline, and failures return nonzero.
Rate-limited status publication also flushes on an idle loop, so a lone
greeting cannot remain unpublished.

An external supervisor must release the voice PCM before stopping either
transport. Dropping transport during a call can cause modem timeouts and
failed recovery. `oneplus8-voice-runtime` owns this ordering and reports
unavailable audio when a helper fails. These are not unconditional boot services.

Restart ownership is still open: on a same-boot relay restart the modem
repeated its APR greeting, but did not re-subscribe to the advertised
notifier. The incoming diagnostic separately queried the genuine current
ADSP state as UP; it did not synthesize a new UP notification to the modem.
That call passed, but does not establish processor-reset recovery.

Ordinary phone configurations enable qualified boot preparation and the
continuous service. Unit B's cold startup and earpiece/Speaker calls are
qualified. Unit A has passed cold boot preparation and local DSP/route checks;
its data-only SIM cannot qualify carrier speech. The discovered APR endpoint
fix is active on both phones without another reboot. Processor-reset recovery,
headset speech, suspend wake and emergency calling remain separate tasks.

## Read-only modem failure comparison

Use `oneplus8-modem-ssctl.py` to compare the modem's failure report before
and after an independently controlled recovery. For each reading, discover
the unique SSCTL service (43, version 2, instance 16 on node 2), open a
fresh `Connection` and call `failure_summary(conn, peer, guard)`. Close the
connection in a `finally` block. Verify the expected boot, modem generation,
transport and ownership in the guard and again before accepting the result.

The query sends one empty `0x22` request with a five-second deadline.
For a reading near a provider timeout, pass `stop_at` as an earlier
absolute monotonic time in seconds. It caps the wait, rejects a send if
the guard finishes too late and discards a reply received at or after
the cutoff. Leave a margin for scheduling and recheck the same provider
after the read. A timeout is inconclusive.

The result gives the length, SHA-256 digest and SYSERR and D3cold flags for the
reason in field `0x10`. It discards private field `0x11`. An empty or
absent reason returns only a zero length. Treat missing data as inconclusive.
A changed digest only narrows the change to the interval between readings.
The report may survive a reset. The caller must use separate evidence for
the timing and health of each modem startup. The query never requests
a shutdown, memory dump or reset.

## Acknowledged modem shutdown diagnostic

`oneplus8-modem-ssctl.py` supplies a caller-controlled SSCTL client. It sends
one empty shutdown request (`0x21`) to the unique modem service 43, version 2,
instance 16 on node 2. The caller must verify ownership and current device
state before sending. Completion requires both the successful QMI response
and shutdown-ready indication within ten seconds. A response alone is not
completion; failure leaves transport teardown to the caller's explicit policy.
The library does not reset hardware, read modem memory, or run automatically.

On unit A on October 6, the acknowledged request before the existing
controlled PCI removal and warm reset allowed firmware loading to reach
Mission again. The replacement transport remained accessible, but DMS online
returned DeviceNotReady. This establishes the shutdown protocol and transport
transition, not complete cellular or voice recovery. The stock power-off and
power-on sequence also uses two warm resets; this test used one. Keep these
differences explicit when implementing recovery. The tests cover actual packet
validation, acknowledgment ordering, timeouts and changed-state rejection.
