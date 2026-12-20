# Continuous call audio on a qualified boot

The earlier two-call recorder stopped every voice helper when it finished.
Subsequent calls still connected but had no audio in either direction. This
service owns the relays and q6voiced, depending on AudioPD, independently of
any recorder. It has no call-count or runtime deadline and never dials,
answers or records audio. GNOME Calls, callaudiod and UCM own gain, mute and routing.

Hardware results below distinguish two OnePlus 8 test handsets as unit A and unit B.

Enable `mobile.oneplus8.voiceRuntime` only after qualifying the current
kernel, mailbox, topology registrations, calibration and desktop audio
stack. Root-owned qualification JSON binds the boot ID, kernel path,
nine loaded module identities and the calibration leaf's bytes/build ID.
Current-boot QRTR wire and real-notifier proofs are still required.
Ordinary both test handsets configurations enable boot preparation and the
continuous runtime. A reboot invalidates the qualification; boot preparation
must qualify the new boot before the runtime starts.

`prepareAtBoot = true` is deployed on both phones' ordinary voice kernels.
Its build manifest binds all module build
IDs and the calibration provider's bytes. Preparation verifies the running
kernel, waits for the real AudioPD UP response, and registers the two topologies
and mailbox once. It writes the current-boot qualification only after the DSP
acknowledges the mailbox. A failed or interrupted attempt cannot silently retry
firmware publication; processor reset, changed modules or an AudioPD restart
also prevent reuse. There is no automatic unload of published DMA.

Seven synthetic boundary tests cover the successful setup/reuse path, a partial
registration failure, kernel/module mismatch, processor/process restart and
pre-existing helper ownership and delayed MHI/PCM discovery. These tests do not establish cold-boot timing or
hardware acceptance. Both phones have passed actual cold boot preparation;
unit B has also passed native carrier calls. Unit A currently has a data-only
SIM, so its local DSP and route checks do not qualify carrier speech.

Startup checks the real AudioPD UP reply and modem APR greeting. q6voiced
renews its mailbox wake lease only while calls own audio. Idle does not
hold a modem wake vote, and a crashed daemon's lease expires within 30 seconds.
The runtime stops after helper failure, changed remote endpoints or mailbox
invalidation. It does not repeatedly restart over a processor reset or
retained DMA. Its failure handler posts a desktop notification that call
audio is unavailable.

The runtime and both relays allow one additional two-second query if
the read-only AudioPD identity lookup times out. They still require the
original process ID and systemd invocation. The runtime checks the modem
generation and mailbox publication on both sides of that retry. A changed
owner, failed second query or invalidated mailbox stops qualification.
Boot preparation and calibration commands keep their existing behavior.
This change has synthetic coverage only. A sustained system bus outage
can still interrupt call audio.

The default-off operational recovery path accepts an `operational_modem: true`
manifest only with a matching generation-aware mailbox module and kernel.
It reads the shared versioned kernel status and the mailbox's atomic publication
receipt. Qualification binds the actual Mission-ready modem generation and
acknowledged mailbox sequence in addition to the normal boot, kernel, module and
AudioPD identities. It neither commands a modem reset nor enables Cellular.

First preparation enables retained mailbox recovery before loading it. A later
generation reuses the pinned topology/mailbox helpers; it never deletes the old
journal or inserts them again. Refresh requires a kernel retirement receipt,
the old runtime's exclusive lock, a completed child-join and balanced calibration
release receipt, and absence of the old calibration module. Uncertain attempts,
changed AudioPD, stale acknowledgments and unbalanced sessions remain unavailable.
The runtime checks the generation throughout its lifetime. These source and
native-build checks do not qualify same-boot recovery on either phone; the
coordinator/service wiring and physical acceptance remain separate work.

Shutdown closes q6voiced before withdrawing transport. Calibration can
unload only after balanced preparation/release without retained memory or
reset. Unacknowledged resources remain pinned for recovery. These lifetime
checks also remain in the calibration provider itself.

The runtime sets the fixed voice port selectors along with the topologies
while idle, before q6voiced opens any PCM. UCM owns media routes, microphone
gain and mute, but leaves those selectors alone. Calls can request HiFi before
q6voiced observes hangup; the kernel correctly rejects changing a busy voice
port. Previously this race made UCM profile switching fail and could leave
only the dummy audio device after a successful call. The paired runtime/UCM
fix passed both transition orderings on hardware: HiFi before PCM close,
and PCM preparation before selecting the call profile. Idle selectors do not
hold an open PCM or modem wake vote. Shutdown restores them after DSP release.

On unit B, twelve consecutive local DSP sessions passed desktop mute,
microphone gain and receive-volume changes, with every calibration released.
The owner subsequently confirmed two-way speech, input gain and mute throughout
a call using the continuous runtime. The earlier two-call listening and
speaker-aware proximity checks passed on the same boot. The later route/gain
update has also passed two successive incoming calls with desktop controls.
Unit B's earpiece/Speaker calls and deliberate proximity behavior are accepted.
The controlled unobstructed call stayed awake in both modes, but an earlier
intermittent unexpected blank remains unexplained. Both phones now retain the
same voice userspace. Processor-reset recovery, Bluetooth speech and
suspend-call wake remain unfinished.

## Loss of audio while mobile data stayed connected

On unit B the desktop audio stack and GNOME Calls were active, and mobile
data remained attached. The continuous voice service had exited. After two
retries the coordinator marked the line unavailable. Its ten stored service
receipts still included the failed voice process. Verify the live units and
their invocation IDs before treating that count as evidence of working audio.

Both relay startup logs showed a five-second timeout reading AudioPD's
process and invocation IDs. The original AudioPD process was still running
and matched the qualification record. The last runtime exit recorded only
the exception type, so its exact command is unknown. In the same interval
the supervisor exited 274 times on slow reads of WWAN intent, service state
and bus properties. The source of that latency is unresolved.

Replaying those query failures in order with ten synthetic owners withdrew
readiness until a healthy observation, without another service start or
hardware action. This tests the supervisor's handling of read failures.
It does not simulate wall-clock delays or simultaneous loss of the relay.

## Bluetooth speech transport

The connected headset on unit B exposes mSBC duplex audio through PipeWire.
That proves a headset profile, not a connection to modem speech: VoiceMMode1
remains a hostless DSP path and must not be opened as an ordinary clocked
PipeWire PCM.

The preserved OnePlus 8 factory mixer/platform configuration routes Bluetooth
voice through SLIMBUS_7_RX/TX. OnePlus's published SM8250 audio driver binds
these ports to the separate `btfmslim_slave` codec; the current mainline AFE and
voice DAI expose only SLIMBUS_0 through SLIMBUS_6. Adding HFP policy alone
therefore cannot supply this stock DSP route.

The same stock source includes `msm-pcm-host-voice-v2.c` and CVP host-PCM
commands. It supports VoiceMMode1 RX capture and TX playback using explicitly
mapped shared memory and notification-driven buffer exchange at 8 or 16 kHz.
This is a candidate for a generic PipeWire bridge, not an implemented route.
Before live use, qualify tap semantics, asynchronous callback ownership,
buffer bounds and cache coherency, acknowledged teardown, microphone mute,
receive volume and headset disconnect fallback. Keep the current internal
speaker/receiver route available until the replacement is qualified.

Mobile NixOS development commit `65e4d9a6` adds patches 0090 and
0091 for session-bound notifications and typed stock PCM packets. Actual
command-wait concurrency, callback removal and literal wire layouts pass
host tests and native ARM64 tests. All six voice modules pass Kbuild and
modpost against the exact production configuration and symbol table with
persistent ccache. Kernel patches pass strict checkpatch.

Mobile development commit `860db61a` adds patch 0092 with a DMA
buffer owner. It allocates a bounded RX capture/TX playback mapping, copies
events into deferred work and claims each returned buffer at ingress with a
publication epoch. Duplicate queued completions cannot reclaim a buffer after
reuse. Input padding is initialized and synchronized across the full
384/768-byte footprint for 8/16 kHz frames.

The owner drains callbacks before detaching endpoint state and retains its
pages, DMA device, modules and borrowed session contract when stop/unmap replies
are lost or AudioPD resets. Thirty-nine actual-C fault/lifecycle cases and
fifty deterministic callback/drain interleavings pass with ASan/UBSan on the
host and native ARM64. All seven voice modules pass ccache Kbuild, modpost,
export and vermagic checks against the exact accepted kernel configuration.

Patches 0093/0094 attach clients to the real voice-session lifetime
and report TX completion when the DSP returns the previous buffer. The
experimental `pkgs/oneplus8-voice-pcm` endpoint provides ALSA capture/playback
only during an active call, propagates uncertain release into session/module
quarantine and turns owner faults into XRUN. It separates queued and completed
positions so drain cannot finish before the final frame is consumed. Nineteen
actual-C endpoint cases and a combined owner/endpoint drain-close test pass.
PipeWire call policy and a hardware-qualified host-PCM route remain unfinished;
mute, volume and headset fallback still require a live modem speech check.
Shared APR modules must not be replaced live; integration requires a complete
kernel image and reboot.

The canonical Mobile `oneplus8` branch now includes all five patches. Ordinary
phone outputs keep their selection and the endpoint disabled. The tested configurations built with
`lib.mkOnePlus8VoiceTrial` and `hostPCM = true` select
the complete kernel, preload the DMA owner, check shared module identities and
load the leaf endpoint after voice preparation. WirePlumber excludes Modem
Voice from ACP probing; paired PipeWire routing remains separate.

Unit B booted and confirmed the complete canary on October 5, 2026. The initial
factory chains accepted mapping, start, stop and unmap but delivered no PCM
notifications. Adding device host-PCM modules under separate topology IDs
restored notifications: a connected call delivered 15,936 RX and 15,872 TX
samples per second over five seconds, excluding playback prefill. Both directions
closed and calibration/module references recovered. The canary now registers
those separate definitions before runtime startup and selects them only when
host PCM is enabled. Ordinary configurations retain factory IDs.

This qualifies live duplex pacing and acknowledged teardown. TX replacement
versus mixing, RX gain/mute position, PipeWire pairing, headset fallback and
Bluetooth speech still need qualification. The registration flag records an
acknowledgement; it does not prove that definitions survive a DSP reset. Existing
SSR and AudioPD ownership checks remain required. No shared module was replaced
during the topology comparison.

Primary source: [OnePlus SM8250 audio kernel, pinned commit
a66ddbf7203bd7d88f17472175db72b70b19cd2f](https://github.com/OnePlusOSS/android_vendor_qcom_opensource_audio_kernel_sm8250/tree/a66ddbf7203bd7d88f17472175db72b70b19cd2f).
