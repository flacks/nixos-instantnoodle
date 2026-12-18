# SDX55 wake from connected standby

The [OnePlus 8 profile](../system/mobile/oneplus8/default.nix) keeps the modem
link active during `s2idle` by default. [Automatic suspend](automatic-suspend.md)
is a separate setting. Incoming calls and texts have woken the test handset
with this link active. Long-duration battery savings, repeat qualification on
another handset and the occasional first-call audio startup failure remain open.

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

### What changed during the two resets

On 18 December 2026 a third delayed startup used the same RAM image and
immediate stop check. USB stayed connected throughout. A
[read-only SSCTL query](../pkgs/oneplus8-voice-transport-diagnostic/README.md#read-only-modem-failure-comparison)
compared the modem's reported reason at four points. The recorder kept
only the length, digest and two flags. No dump was requested.

| Reading | Reason length | Digest comparison | SYSERR | D3cold |
| --- | ---: | --- | --- | --- |
| Installed system before the test | 42 bytes | Baseline | Absent | Absent |
| Delayed first provider, before timeout | 42 bytes | Same | Absent | Absent |
| Third modem generation, after recovery | 55 bytes | Different | Absent | Absent |
| Installed system after restart | 42 bytes | Same | Absent | Absent |

The host lowered STATUS first. The modem's STATUS fell 67–116 ms later
and remained low across the mode 2 HELLO and the second reset. It rose
again after roughly 33.9 seconds. Neither ERRFATAL line sampled high in
6,253 readings. During recovery the widest interval spanning two adjacent
reads was 33 ms. Short pulses could have escaped sampling.

All three delayed trials produced the same sequence of loader reads. The
intermediate attempt made eight reads across images 37 and 40, skipped
image 34 and requested memory debug. After the first provider timed out,
the final module acknowledgment took 40.86 seconds and the first sample
with all ten services ready took 68.45 seconds. The retired EFS instance
again failed with an I/O error. Its replacement passed the ownership
check. Cellular and Wi-Fi HTTPS and IMS registration passed before and
after removing the temporary overrides. On the return boot the installed
system started all ten services on its first attempt. They kept the same
invocations across two checks, with no failed units. This run did not
exercise suspend or calls.

The 55-byte report differs from the 87-byte report with both flags seen
during an earlier link removal. The two readings span the remaining
firmware wait and both resets, so they cannot tell us when the report
changed or why the loader requested debug mode. Keep the two-reset limit.

### A second reading near the firmware deadline

A fourth delayed RAM boot sampled the same provider twice. The recorder
checked the boot, modem generation, service invocation, PID and start time
on both sides of each read. The late query had a hard cutoff at 117 seconds
of provider age. It finished 9.94 seconds before the provider closed its
120-second window. Both readings matched the installed 42-byte report.
After recovery, the 55-byte digest matched the previous delayed boot. The
installed system returned to the original digest on restart. Neither flag
appeared in any reading.

The report could still have changed in the last ten seconds, during either
reset or during startup of the replacement modem. The readings cannot
identify the reset responsible or establish that the report caused the
mode 2 request. The modem STATUS line fell 50–103 ms after host STATUS
and stayed low for about 33.8 seconds. Neither ERRFATAL line sampled
high in 6,239 reads. The widest span across two adjacent reads during
recovery was 34.32 ms.

All four delayed boots followed the same sequence of loader reads. The
table uses the kernel's Mission doorbell message as the starting marker
and the runtime provider's advertisement as the end marker. All five
boots used the same kernel image.

| Startup | Time to advertise | Module bytes acknowledged per start |
| --- | ---: | ---: |
| Ordinary RAM boot, one sample | 6.89 s | 603,100 |
| Delayed first attempt, four samples | 35.71–36.50 s | 0 |
| Recovered third attempt, four samples | 3.78–4.08 s | 603,100 |

These intervals support starting the provider promptly. They do not
establish a firmware cutoff. On the fourth boot the last module
acknowledgment came 39.72 seconds after timeout, and all ten services
were ready by 68.51 seconds. The retired filesystem service again reported
an I/O error. Its replacement and both network paths passed before and
after removing the temporary overrides. USB stayed connected. No dump,
suspend, call or SMS was involved.

On the return boot the installed supervisor temporarily reported the
voice runtime as unavailable despite an active process. It qualified
the same invocation by 120.23 seconds of uptime. Both health checks
passed with zero failed units. A replay of either a changing activation
state or a failed job lookup selected a 30-second wait in the installed
supervisor and 500 ms in the candidate. Both kept the original start.
The installed supervisor did not record which observation failed.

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
