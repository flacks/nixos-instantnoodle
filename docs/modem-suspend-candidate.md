# SDX55 wake from connected standby

The [OnePlus 8 profile](../system/mobile/oneplus8/default.nix) keeps the modem
link active during `s2idle` by default. [Automatic suspend](automatic-suspend.md)
is a separate setting. Incoming calls and texts have woken the test handset
with this link active. Long-duration battery savings, repeat qualification on
another handset and the occasional first-call audio startup failure remain open.

## Modem service discovery on 22 December 2026

An internal error opening a DMS client can mean the service has not been
announced. It can also occur with a complete directory. There was no
directory snapshot during the failed boot at `bf0d8ab`, so its cause is
still open.

An earlier SDX55 capture showed ten services at 538.60 seconds of uptime.
WDS, DMS and NAS were all missing on node 3. A single addressed QRTR HELLO
was followed by 19 services including all three at 538.69 seconds, then
43 at 540.73 seconds. The previous startup sequence had already exited.

The [startup coordinator](../pkgs/embedded-sdx55-boot/coordinator.py)
now records `details.discovery` after the runtime firmware acknowledgement.
Check this alongside `details.flow` in
`/run/embedded-sdx55-boot/operational.json`. A request marked `submitted`
means the kernel queued a HELLO. Look for the required service IDs, a
readable operating mode and the ten service owners before counting success.
The [directory check](../pkgs/embedded-sdx55-boot/discovery.py) allows one
request only for the observed early service set with Cellular enabled,
the modem router present, and the current firmware owners and generation
verified. The matching [IPCR driver](../system/mobile/linux-7.3/patches/qrtr-mhi-rediscover.patch)
rejects stale and repeated requests. No other IPCR device exposes the control.

If all three services are present but allocation fails, the supervisor
continues read-only probes. A late reply can allow startup even after the
three-minute request window closes. A missing or ambiguous reply to a
submitted request consumes that request. There is no automatic hardware
reset for a directory or allocation error.

Replaying the archived list through the coordinator with a simulated
nine-minute delay and two supervisor restarts produced one request and
one firmware transfer. Supplying the healthy 43-entry directory let all
ten services start. A separate test with a complete directory and a failing
DMS query issued no refresh.

The first installed boot of `8c0d2fd` had 43 node 3 services and a readable
operating mode. The live module matched the ARM build. Only the embedded
modem exposed the write-only attribute. The online unit confirmed radio
mode at about 59 seconds of uptime. All ten owners qualified by 81.34
seconds with zero retries, resets or directory refreshes. The handset
passed cellular HTTPS, IMS voice and SMS availability, AudioPD, both voice
relays and the PCM helper checks. At 253 seconds the same ten service
invocations were still present and the connectivity checks passed again.
This was a normal startup. Recovery of a real stalled directory still
needs an on-device observation.

Two further ordinary restarts of the same image reached Online at 59.25
and 58.14 seconds. The ten services were ready by 81.14 and 79.16 seconds.
Each boot kept its original ten invocations through the last check at
266.59 and 262.72 seconds respectively. Cellular and Wi-Fi HTTPS returned
200 and IMS reported voice and SMS available. Neither restart needed a
directory refresh or logged a DMS allocation error.

A separate offline test exposed a gap in `8c0d2fd`. An unreadable
NetworkManager policy at either final discovery check could strand
startup with just the two firmware services. An incomplete settings file
could also raise a parser error. The follow-up in `31dcbaf` waits for a
valid policy and rechecks service ownership. A previously armed refresh
remains spent. The failure was reproduced offline.

The package passed 294 tests locally and on ARM, plus nine local Online
tests. A separate replay fed the packaged settings reader a missing
section, a missing WWAN key and an invalid boolean at each of the three
policy reads. All nine cases reached ten services after valid settings
and a complete directory returned. Repeating the cases with a fresh
coordinator reading the same journal produced the same result. No
case repeated the modem start or sent a refresh.

### Installed discovery fix and subsequent service checks

The installed package from `b606476` includes `31dcbaf`. Its live
coordinator matched the tested build. The handset found 43 entries
and a readable mode by 57.26 seconds of uptime. Radio Online succeeded
at 59.67 seconds. Wi-Fi and USB observers first saw all ten services
ready at 81.34 and 81.71 seconds. The same supervisor and ten service
invocations were present at 120.46, 269.83 and 469.14 seconds.
Cellular and Wi-Fi HTTPS returned 200. IMS reported voice and SMS
available, and both voice relays passed. No directory refresh, DMS error
or service restart occurred. This normal boot did not exercise the
stalled-directory or interrupted-policy paths.

Service admission reads the settings again after discovery. In an
offline replay of the installed package, removing the settings file
or supplying an invalid boolean just before Online, IMS or the voice
runtime started left the coordinator unavailable with two, five or
eight owners respectively. Restoring the file did not resume startup.

The follow-up in `7e6de6a` keeps the original deadline, retry count
and owners when the coordinator cannot verify policy before dispatch.
Once it records dispatch, the ordinary job reconciliation rules apply.
An unjoined child still blocks progress.

The revised package passed 297 tests locally and on ARM, seven installation
checks and nine local Online tests. An offline replay interrupted the
second policy read with four different file states at each of the ten
service starts. With the file restored, a fresh coordinator reading the
same journal qualified all ten services exactly once in all 40 cases.
The nine discovery cases passed both with and without coordinator restart.

### Installed service admission check

The test handset booted the package from `295cd59`, which includes
`7e6de6a`. The running supervisor used the same three Python files
checked in the ARM package. The kernel and firmware stayed unchanged.

USB first showed all 43 modem entries and a readable mode at 56.35
seconds of uptime. The radio came online at 58.70 seconds. Wi-Fi and
USB saw all ten services ready at 80.79 and 80.80 seconds respectively.
The same supervisor and ten service invocations were present at 119.71
and 263.55 seconds. Cellular and Wi-Fi HTTPS returned 200, IMS reported
voice and SMS available, and both voice relays passed. The online unit
logged no DMS or QMI errors. No service restarted or requested a
directory refresh.

This was an ordinary boot. Recovery after an interrupted settings read
or a stalled directory still needs observation on hardware. A complete
directory with an unreadable modem mode remains a separate case.

## Voice service and modem startup on 22 December 2026

A handset could still report working data and IMS registration after the voice
runtime had stopped. In one observed failure the two transport helpers timed
out five times across three starts while asking systemd for the AudioPD owner.
The first runtime exit did not record its cause. The timeout evidence explains
the failed starts only.

The [runtime and relays](../pkgs/oneplus8-voice-transport-diagnostic/audio_owner.py)
now check the already qualified AudioPD invocation and sole live process in
the systemd cgroup. This relies on the single-process Type=exec unit and the
trusted invocation attribute. A failed check invalidates the qualification.
Preparation still reads MainPID and InvocationID from systemd and the runtime
still checks the real AudioPD UP response. A joined read timeout during
service admission can be observed again within the same deadline. No extra
service starts or hardware resets are authorized by that timeout.

On each of two handsets an isolated copy of the earlier check raised the
injected systemctl timeout. Over the next 50 seconds the new code completed
51 runtime checks and 102 relay qualification checks without a subprocess
or a leaked descriptor. Both observations agreed with the manager before
and after. The live system bus remained operational throughout.

Two ordinary boots of the same test image at `bf0d8ab` showed a separate
startup failure. Both reached transport-ready with 603,100 runtime firmware
bytes acknowledged. The online service began 4.80 and 4.78 seconds after
the runtime firmware service started.

| First boot | Second boot |
| --- | --- |
| All nine DMS client allocations failed with QMI error 3 before reading the radio mode. | The modem accepted the mode request and confirmed online. |
| The same read still failed 113 seconds after the last service exit. Only two services qualified. | All ten services qualified without retries, overrides or modem resets. |
| No radio mode write or voice startup occurred. | Cellular HTTPS, IMS voice and SMS registration and an outgoing call passed. |

The call rang back, stopped ringing on answer and carried clear two-way
speech. All ten owners remained unchanged. An audio warning followed the
first termination event by 31 ms. HiFi returned, both PipeWire endpoints
suspended and all ten ALSA PCM endpoints closed.

A real prolonged manager outage, the original runtime exit and automatic
recovery from persistent DMS allocation failure remain unqualified. A DMS
error alone provides no proof of a missed firmware request or authority to
reset the modem.

## Startup and wake checks on 18 December 2026

Two temporary Linux 7.3.7 boots used the two-cell IOMMU map fix from
mobile-nixos `f6d9adc7` and the service changes through `db484219`. Both
acknowledged all 603,100 runtime module bytes on the first attempt. The ten
modem services were ready by 84.69 and 78.74 seconds of uptime. Neither
startup required a modem reset.

On the second boot the phone was locked, unplugged and connected to Wi-Fi.
Waydroid was running with its display asleep. Each row covers one suspend.

| Trigger | Time asleep | Wake evidence | Observation |
| --- | ---: | --- | --- |
| 80 s timer | 79.11 s | RTC interrupt | Screen stayed dark |
| Incoming call | 35.15 s | Modem interrupt, 261 s before alarm | Call reported 1.487 s after resume, display lit and phone vibrated |
| Carrier SMS | 9.50 s | Modem interrupt, 287 s before alarm | SMS reported 1.491 s after resume, display stayed dark |

For each incoming event, check for an MHI interrupt and wake-source
activation immediately before the end of `machine_suspend`. Match the
ModemManager incoming event to the same interval using the boot clock.
An earlier modem filesystem handshake can also trigger wake. Neither trace
showed one before the corresponding event. All ten service invocations
remained unchanged, and mobile HTTPS and IMS voice and SMS checks passed
after each resume.

DDR stayed at 300 MHz for nearly the entire sleep interval in each test,
with zero deep entries. The caller hung up before answer, so two-way audio
remains untested here. These runs used temporary service overrides.

### Incoming wake after a missed firmware request

A separate RAM boot used the same kernel and the immediate stop check
from `3faf196`. Delaying the first runtime provider by 32 seconds reproduced
the [earlier missed request](../pkgs/embedded-sdx55-boot/README.md#handset-recovery-check).
The provider saw no module request by the end of its 120-second window.
The supervisor used both permitted resets without operator intervention.
Linux verified both transport retirements. The second loader requested
images 37 and 40 and then sent a mode 2 HELLO. The third completed the
transfer and the modem acknowledged all six module ranges.

| Seconds from the first provider's timeout | Earlier trial | Immediate stop check |
| --- | ---: | ---: |
| Last module acknowledgement | 61.90 | 42.09 |
| First sample with all ten services ready | 98.23 | 69.69 |

Across the two resets, 18 stops had no prior invocation, control group or
job. The observed time from job submission receipt to the next coordinator
step was 0.24–0.33 seconds for those stops and 1.29–1.33 seconds for the
two previously used services. The status recorder sampled every 40 ms
during shutdown. Each column represents one boot. Network registration
and other startup work also affect the time to readiness.

The old modem filesystem service reported an I/O error during teardown.
Its failed invocation remained visible in systemd. The replacement ran
under a new invocation and the supervisor stayed up. During network
configuration, the modem registered for about 180 ms, then returned to
searching. The IMS helper waited through that interval and published
IMSD 1.01 seconds after registration returned.

The recovered modem passed three unplugged `s2idle` checks with Wi-Fi
connected and Waydroid running with its display asleep.

| Trigger | Time asleep | Wake evidence | Observation |
| --- | ---: | --- | --- |
| 80 s timer | 77.49 s | RTC interrupt | Screen stayed dark |
| Incoming call | 11.13 s | Modem interrupt, 286 s before alarm | Call reported 1.515 s after resume, display lit and phone vibrated |
| Carrier SMS | 9.02 s | Modem interrupt, 286 s before alarm | SMS reported 1.519 s after resume, display stayed dark |

Both incoming events met the same timing and filesystem checks as the
ordinary boot. All ten service invocations remained unchanged. Cellular
HTTPS and IMS voice and SMS registration passed after each resume.
The caller hung up before answer. DDR spent nearly all three intervals
at 300 MHz with no deep entries. The reason for the loader's mode 2
request after the first reset remains unknown.

### First startup with the service retry fix

One RAM boot paired the same Linux 7.3.7 image with the
[service retry fix](../pkgs/embedded-sdx55-boot/README.md) at `79d6744`.
The installed system supplied the boot menu and service conditions.
Temporary systemd overrides selected the supervisor, runtime provider
and IMS helper. No failure was injected.

The modem acknowledged all 603,100 bytes by 55.05 seconds of uptime. It
registered briefly for about 160 ms while network settings changed. The
IMS helper waited until registration returned and published IMSD 1.01
seconds later. All ten services were ready at the 87.84-second sample.
The supervisor needed no retry or reset.

| Trigger | Time asleep | Wake evidence | Observation |
| --- | ---: | --- | --- |
| 80 s timer | 78.94 s | RTC interrupt | Screen stayed dark |
| Carrier SMS | 7.28 s | Modem interrupt, 288 s before alarm | SMS reported 1.541 s after resume, screen stayed dark |
| Incoming call | 13.23 s | Modem interrupt, 283 s before alarm | Call reported 1.477 s after resume, display lit and phone vibrated |

The tester sent an SMS during the call window and called during the
second window. Both observers ran in each window and recorded exactly
one incoming event per window. A modem interrupt preceded both wakes
by less than 0.5 ms. Neither trace showed a modem
filesystem handshake between resume and delivery. All ten service
invocations stayed unchanged. Cellular HTTPS and IMS voice and SMS
registration passed after each wake. DDR spent nearly all three
intervals at 300 MHz and recorded no deep residency. The caller hung
up before answer.

The interrupted status read followed by a rejected voice service start
was reproduced in offline tests. Each supervisor build passed
seven simulated failure cases. The tests covered retry limits,
turning cellular off and preventing a retry of firmware services.
The handset did not encounter that rejection on this boot.

### Voice startup on the return boot

On returning to the installed build, systemd had activated the voice
runtime by 75.60 seconds. The supervisor still reported the start as
pending at 104.23 seconds, although systemd showed a successful result
and no outstanding job. The supervisor accepted that same invocation
by 107.33 seconds. All ten services were ready by 114.80 seconds and
remained up through two health checks.

The installed build retained an earlier `unavailable_reason` after
recovery. Check the current flow phase, matching process identities
and live cellular service before interpreting that field. The first
failed observation was not captured.

In an offline replay, both a service becoming active between samples
and a failed job lookup led the installed supervisor to wait 30 seconds.
The candidate checked again after 500 ms in both cases and accepted the
existing invocation. Neither replay issued a second voice start or a
modem reset. A completed job with a rejected start exercises a separate
retry path.

### One skipped voice start on the handset

A separate RAM boot used the supervisor and all ten service conditions
from `79d6744`, with the kernel path bound to the installed system. The
EFS unit kept all four device checks. A temporary final `ExecCondition`
on the voice runtime returned 1 once, after its normal check passed.
Systemd skipped the first start before executing the voice program.

| Uptime | Observation |
| ---: | --- |
| 52.25 s | The modem acknowledged all 603,100 firmware bytes. |
| 72.20 s | The test condition skipped the first voice start. |
| 74.35 s | A new systemd job and invocation passed both voice conditions. |
| 81.30 s | All ten services were ready in the first modem generation. |

The supervisor recorded the rejected invocation and retried only voice
2.149 seconds after the skip. Both jobs used the same unit and the
original service phase deadline. All eight earlier invocation IDs stayed
the same through readiness. The voice route started after the retry.
No modem reset or firmware reload occurred.

Cellular HTTPS and IMS voice and SMS registration passed before and
after removing the overrides. The installed system then passed two
checks with the same ten invocations across both checks.

This run tested a completed, rejected start. Only the offline tests
combined that rejection with a failed status read. The handset used
the installed voice programs and manifests. It did not run a full
candidate system, suspend or handle a test call during this boot.

### First installed generation with all ten service checks

The installed Linux 7.3.7 system used the device profile at `79d6744`
and mobile-nixos at `f6d9adc7`. The coordinator and ten service units
matched the build. All fourteen conditions ran successfully, including
the four extra modem filesystem checks. No temporary systemd overrides
were present.

The modem acknowledged all 603,100 runtime bytes on its first attempt.
During the initial network update, ModemManager reported registration
at 66.20 seconds of uptime and returned to searching by 66.35 seconds.
The IMS helper waited through that interruption. It published IMSD
about one second after registration returned and accepted the start at
72.47 seconds. The 87.23-second sample showed all
ten services with no retry or modem reset. Cellular HTTPS, IMS voice
and SMS registration, Wi-Fi, Android and both camera enumerations passed.

## Changes and ownership

The kernel keeps the modem in PCI D0, retains its PCIe root resources and QRTR
signaling channels, and pauses host-side MHI event handling. Pending modem events
request a hard system wake. Resume restores host processing and reconciles the
rings. This uses host ownership throughout; it does not implement an ADSP DRV
handoff or send a wire-level M3 request. Runtime PM, other controllers and other
sleep modes retain their existing behavior.

ModemManager explicitly disables twelve optional bearer WDS Event Report fields
whose callback consumes no values. Packet-service disconnect indications, the
modem-wide data-system subscription, NAS, voice and SMS are unchanged. The test
executes the real request factory against libqmi and inspects every flag.

The stack includes the QRTR preparation bookkeeping fix (`ccdf1a0`) and the
inaccessible-register resume guard (`5166460`). The new retained-link patch is
independent of the temporary PCIe snapshot and wake-probe diagnostics; neither is
included here.

## Check the profile

Use the usual owner configuration, firmware and native ARM builders. Check
that the evaluated configuration includes the following profile defaults.

```nix
{
  mobile.development.sdx55FastLinkOn = true;
  mobile.development.geniSerialSuspendIrqGuard = true;
  mobile.development.sdx55ResumeWakeVote = true;
}
```

The standard modem module supplies quick suspend/resume handling and the WDS
patch. The latter two settings preserve the UART guard and ordinary-resume
fallback used in the tests. Their individual effect on modem wake remains
unknown. Keep automatic suspend blocked until
bounded target qualification is complete. Build the exact production kernel with
its persistent ccache compiler on a native ARM builder; see
[the rebuild workflow](diagnostics.md).

Kernel post-patch checks execute extracted production callbacks covering fast
suspend/resume, pending-event wake, late transmit wake, PCI D0 retention and
rollback, QRTR channel preservation and root-resource pairing. Scope checks cover
other devices and ordinary sleep. The ModemManager request test also runs during
package installation checks.

## Earlier diagnostic builds and limits

On a handset with a physical Tello SIM, the diagnostic kernel plus the final WDS
candidate produced these separately observed modem wakes:

| Trial | Trigger | Machine-suspend interval | Result |
| --- | --- | ---: | --- |
| C43 | SMS | 25.438 s | Modem interrupt before resume; SMS after thaw |
| C44 | SMS | 13.736 s | Modem interrupt before resume; SMS after thaw |
| C45 | Incoming call | 13.536 s | Wake/ring; intermittent initial audio-route failure |
| C46 | Incoming call | 11.677 s | Wake/ring; initial Earpiece and speech accepted |

All four used normal CPU idle, completed cleanup, and retained network/IMS
service. Kernel traces distinguish modem wake from RTC fallback and a dark screen.
SMS CPU wake does not imply screen illumination under the user's notification
policy. C44 also had user-owned SSH sessions, an external traffic variable.

The source cleanup preserves the MHI/PCI/QRTR runtime files byte-for-byte from
the diagnostic variant. The PCIe root diff removes snapshot logging calls while
preserving resource transitions. The cleaned kernel still needs its own hardware
qualification; source equivalence is not a new hardware pass.

The final ModemManager output is
`/nix/store/snnqw96f83rz8w6x78glkj6dsfwpziks-modemmanager-1.24.2`;
its binary SHA-256 is
`bbdeede8eb3f7d5c8b5bb3fe1d8520ed25d9df5b63e20fa8364f6650cc842f87`.
This matches the live candidate used in C43–C46. The handset used a runtime
service override: a reboot restores its installed package unless the candidate
has subsequently been integrated and deployed.

C45's locked-screen call view exposed only the legacy Speaker toggle. Later awake
calls and C46 exposed Earpiece normally. First-call initialization after replacing
ModemManager is a hypothesis, not an established cause or a fixed bug. Preserve
this separate lifecycle regression when qualifying the persistent configuration.

Next measure charge-counter deltas across a screen-off baseline and one bounded
RTC sleep. Record actual sleep residency, early wake, trace completeness and
post-resume modem health. Do not derive daily battery life from a short current
sample or count an early wake as sustained sleep.

## First sustained-power measurement (C47)

The unchanged diagnostic image completed 594.278 seconds of machine suspend;
all eight CPU idle counters advanced and the modem/IMS/Wi-Fi recovered. The
PM-core wake-IRQ record identified RTC141. Its ordinary handler ran after the
machine-suspend trace interval, so the strict trace-only classifier remained
unattributed; the separate PM-core record supplies the wake attribution.

Fuel-gauge endpoints measured about 1.384 W over the five-minute screen-off awake
baseline and 1.368 W across suspend entry/resume. This small difference does not
establish useful savings given gauge quantization and model error. The successful
wake path is therefore not yet a qualified battery optimization. Automatic
suspend remains blocked.

Postflight CX/AOSS/DDR hardware sleep records showed zero entries. Validate those
records and inspect clock/power-domain requests next; no particular driver is
proven responsible. Software residency time counters may exclude frozen time and
must not independently be treated as evidence of a failed sleep. C45's separate
audio-startup issue also remains open.
