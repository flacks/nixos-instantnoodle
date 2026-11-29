# SDX55 retained-link sleep candidate

This opt-in OnePlus 8 candidate keeps the embedded modem reachable during
`s2idle`. It does not enable automatic suspend. Long-duration battery savings,
repeat qualification on another handset and the occasional first-call audio startup failure remain
open.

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

## Reproduce the candidate

Use the usual owner configuration, firmware and native ARM builders. Add this
explicit development override while preparing a canary build:

```nix
{
  mobile.development.sdx55FastLinkOn = true;
  mobile.development.geniSerialSuspendIrqGuard = true;
  mobile.development.sdx55ResumeWakeVote = true;
}
```

The standard modem module supplies quick suspend/resume handling and the WDS
patch. The latter two kernel overrides preserve the qualified UART guard and
ordinary-resume fallback used by the test cohort; they are not evidence that
both are necessary for retained-link wake. Keep automatic suspend blocked until
bounded target qualification is complete. Build the exact production kernel with
its persistent ccache compiler on a native ARM builder; see
[the rebuild workflow](diagnostics.md).

Kernel post-patch checks execute extracted production callbacks covering fast
suspend/resume, pending-event wake, late transmit wake, PCI D0 retention and
rollback, QRTR channel preservation and root-resource pairing. Scope checks cover
other devices and ordinary sleep. The ModemManager request test also runs during
package installation checks.

## Hardware evidence and limits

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
