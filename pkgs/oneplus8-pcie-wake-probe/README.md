# PCIe2 wake-pin diagnostic

This development-only module tests the existing input-only PCIe WAKE# GPIO on
OnePlus 8. It does not replace/unbind PCIe, touch modem firmware, drive a GPIO,
enable automatic suspend, or enter sleep. The shared `system.build.oneplus8PcieWakeProbe`
output is built on demand and is not included in the normal system closure.

It requires the exact production kernel and refuses a different board/controller,
an unbound controller, an existing wake IRQ, a busy GPIO, or an already asserted
WAKE# line. The Linux dedicated-wake-IRQ helper supplies the masked interrupt
handler and automatic system-sleep arm/disarm sequence. Explicit attach/unload
holds the system-sleep fence before the controller lock. A controller devres
action cleans up on unbind without taking the outer fence; later module removal
does not touch resources of a re-probed controller.

Unload removes the IRQ and input claim, restores any previously configured IRQ
trigger, and restores wake capability if the diagnostic enabled it. For a newly
mapped IRQ with `IRQ_TYPE_NONE`, the unused mapping retains its falling-edge
configuration; there is no valid previous trigger to restore. An existing enabled
wakeup source is left intact. `attached` and `wake_irq` are read-only parameters.

An owned synthetic platform child records PM phases through `device_type.pm`.
It has no hardware driver and keeps default runtime PM disabled; prepare returns
zero so direct-complete does not bypass observations. Platform core owns final
release, including references retained after unregister. The child is removed
under the sleep fence, outside the controller lock. On controller unbind it stays
registered but inert until module exit. Sleepable GPIO readers share a mutex with
cleanup, which marks the adapter detached before releasing resources. The noirq
callbacks inspect only IRQ software state, reject detached snapshots and never
read GPIOs or acquire sleeping locks.

The GPIO IRQ mapping remains allocated across PCIe controller unbind while the
SM8250 TLMM provider stays bound. Provider removal is outside this diagnostic's
scope: do not unbind TLMM during a loaded trial. The package requires built-in
SM8250 pinctrl, but that alone does not prevent an explicit provider unbind.

Read-only snapshot arrays are comma-separated:

| Parameter | Elements |
| --- | --- |
| `levels` | Raw input at suspend_late, resume_early: 0/1 or negative errno |
| `irq_states` | Flags at suspend_noirq, resume_noirq: wake=1, armed=2, disabled=4, masked=8 |
| `irq_types` | Linux trigger type at suspend_noirq, resume_noirq |
| `phase_counts` | suspend_late, suspend_noirq, resume_noirq, resume_early counts |

Initial values are `-ENODATA` and zero counts. The noirq phases run after core
arming and before core disarming respectively. A delivered IRQ can clear its
armed flag before resume; compare wake IRQ and interrupt counters too. High raw
levels at both ends cannot exclude a missed brief pulse. These are observations,
and the probe does not change arming, trigger type or handler based on them.

`python3 test.py` runs the actual module C against failure-injecting API doubles.
The native ARM package also runs these tests, builds with Kbuild warnings as
errors, compares the exact production config, uses its actual full-build symbol
table, checks vermagic, and audits module imports. Its output records the baseline
kernel and hashes. No target-side compiler or headers are installed.

Loading is a separately approved, digest-bound diagnostic. A bounded canary must
retain independent management access, arm an RTC fallback and timed unload, prove
the live image/boot and module hashes, and restore the original state. Merely
attaching the wake IRQ does not prove that the modem asserts the pin, that PDC
delivers it during sleep, or that an incoming call wakes the phone. Final support
belongs in the PCIe controller driver after hardware qualification.
