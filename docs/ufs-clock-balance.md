# Qualcomm UFS clock-reference leak

Chimera's C47 measurement showed no useful difference between screen-off idle
(about 1.38 W) and 594 seconds of sustained `s2idle` (about 1.37 W). Subsequent
read-only inspection found the UFS controller's clock enable counts increasing
despite runtime suspend: over 20 seconds, the AXI, AHB, UniPro and TX-symbol clock
counts rose from 1918 to 1921. Fifteen of the 41 samples reported the controller
as runtime-suspended while those references remained held.

The previously deployed source lacked upstream commit
[`f07317a8d57f382ec505597816271dd72ffa20c7`](https://github.com/torvalds/linux/commit/f07317a8d57f382ec505597816271dd72ffa20c7).
The Qualcomm lane-clock helper obtains every controller clock, overlapping the
UFS core's clock ownership. Its enable helper also lacks an already-enabled
guard. Clock setup during Hibern8 resume and the variant resume callback both
enable lane clocks; the old helper can therefore acquire two references while
its guarded disable releases only one. These accumulating references prevent
clock shutdown.

The shared kernel configuration backports the upstream fix without changing its
code: acquire only the lane symbol clocks, make repeated enable idempotent, and
unwind partial failures in reverse order. Original upstream authorship is
preserved; the backport and local integration are signed by Jean Lucas.

The regression compiles the three actual production helpers with counted clock
handles. It covers independent core-clock ownership, repeated enable/disable,
one-lane devices, ACPI's no-clock path, deferred lookup and partial-enable
failure/retry. The old code fails ownership and repeated-resume checks; the
backport passes. The kernel build runs the same checks and compiles `ufs-qcom.o`
with warnings as errors. The earlier UFS command/clock-scaling lock-order fix is
unchanged.

This is a demonstrated reference-count defect, not proof that it accounts for
all of C47's power consumption. Retained modem PCIe resources and other clock
consumers may still prevent deeper SoC sleep. The RPMh statistics driver obtains
the `cxsd`, `aosd` and `ddr` record names from firmware memory, so their presence
supports a correctly identified layout; zero counters alone do not identify a
blocking client.

## Hardware qualification

The storage driver owns the mounted root device. Do not unload it, unbind the
controller or manually decrement clock references on a running phone. A fresh
boot into the candidate is needed to remove already-leaked references.

First compare clock references across ordinary runtime suspend/resume. Require
bounded, non-accumulating counts and normal storage operation. Then repeat a
bounded RTC sleep with before/after clock and SoC sleep counters and a comparable
battery sample. Preserve modem wake qualification: reducing power votes could
expose another dependency in the previously working wake path. Automatic suspend
must remain blocked until those boundaries are qualified. No battery-runtime
improvement or physical pass is claimed by the source tests or build alone.

### Chimera boot and runtime-PM check, 2026-10-21

The candidate booted successfully on Chimera. Full boot-partition readback,
kernel digest and loaded module build notes matched the prepared image. During
a 20-second read-only observation, the controller was runtime-suspended in 17
of 41 samples; all six observed UFS clock enable counts were zero in every
suspended sample. Core clocks ranged from zero to one and lane symbol clocks
from zero to two, returning to zero instead of accumulating references. The
nonzero active lane count includes the core's independent ownership and is not
itself a leak.

No storage error, timeout or reset appeared in the boot's filtered kernel log.
Modem data and IMS were connected, voice services were ready, and the sleep
inhibitor remained held with no RTC alarm. This qualifies the first boot and
ordinary runtime-PM observation only. No system-sleep attempt was made in this
installation check; repeat power measurement and incoming-call/SMS wake checks
remain pending before claiming a battery benefit or enabling automatic suspend.

### Chimera matched power comparison (C48), 2026-10-21

One five-minute screen-off baseline followed by one ten-minute RTC sleep used
the same Power Saver profile and unchanged radios as C47:

| Fuel-gauge estimate | Before (C47) | With the fix (C48) |
| --- | ---: | ---: |
| Screen off, awake | 1.384 W | 0.983 W |
| Sleep, including entry and resume | 1.368 W | 0.558 W |

C48 recorded 598.977 seconds in `machine_suspend`, one successful PM cycle,
no new PM failures and increased s2idle usage on all eight CPUs. The PM core
recorded RTC IRQ 141 as the wake source. The IRQ handler ran 23.502 ms after
the machine-suspend exit marker, so the deliberately strict trace-only
classifier still reports `unattributed`; its raw result is retained separately
from the corroborating PM-core evidence.

This sample used 22 mAh during the 300.668-second awake interval and 25 mAh
during the 600.786-second entry/resume envelope. The estimated reduction was
29% awake and 59% asleep. These are short fuel-gauge comparisons using endpoint
voltages, not proof of all-day battery life or savings under every workload.

After resume, a further 41-sample observation found 22 runtime-suspended
samples, all with zero UFS clock references. Storage logs remained free of
errors; data and IMS were connected, voice services were ready and Bluetooth
remained powered. Cleanup restored the sleep inhibitor and removed the RTC
alarm and temporary sleep configuration.

CX/AOSS/DDR firmware statistics still show zero counters, so deeper SoC collapse
is not established by those statistics. Generic power-domain time accounting
uses a monotonic clock that excludes suspended wall time; zero idle-time deltas
must not be read as proof that a domain remained powered throughout this sleep.
Incoming call/SMS wake on this kernel and further standby-power diagnosis remain
next; automatic suspend stays blocked.
### Chimera incoming-call wake (C49), 2026-10-21

The same UFS-fixed kernel passed one incoming-call wake check. It spent 36.516
seconds in `machine_suspend`; modem MSI 227 and the `mhi1` wake activation both
preceded machine-suspend exit, well before the 120-second RTC fallback. The
trace was complete, all eight CPUs incremented s2idle usage and PM recorded one
additional success with no failures. The operator confirmed wake/ringing,
initial Earpiece selection and two-way speech.

The incoming call reached connected state and ended normally. Boot, kernel,
module identities and the modem/voice service owners were unchanged; data and
IMS remained connected, and Wi-Fi recovered. Cleanup cleared the alarm and
temporary sleep configuration, stopped the restore timer and restored the
sleep inhibitor. The optional PM-core wake IRQ field returned `ENODATA`; it is
recorded as unknown, while wake attribution comes from the complete modem trace.

This qualifies one call-wake cycle on the power-saving kernel, not long-term
reliability. SMS wake on this kernel remains to be checked, and automatic
suspend remains blocked.

### Chimera SMS wake (C50), 2026-10-21

One ordinary incoming SMS also woke the same kernel. The trace recorded 41.778
seconds in `machine_suspend`, followed by modem MSI 228 and `mhi1` wake activation
before machine-suspend exit and well before the RTC fallback. One incoming-SMS
Added event arrived 1.194 seconds after machine-suspend exit, 11 ms after
userspace thaw completed. No message text or phone number was read or saved.
The operator observed Chimera return online shortly after sending.

All eight CPUs incremented s2idle usage, PM recorded another success with zero
failures, and modem/voice service owners and boot/kernel/module identities were
unchanged. Wi-Fi and cellular data converged back to connected during the
post-resume checks; IMS remained active. Cleanup removed the alarm and temporary
configuration and restored the sleep inhibitor.

C49 and C50 qualify one incoming call and one SMS wake on the UFS-fixed kernel.
They do not establish long-term reliability or a screen-lighting policy. Further
standby-power diagnosis and automatic-suspend policy qualification remain;
automatic suspend is still blocked.

### Chimera sleep-resource trace (C51), 2026-10-21

The unchanged kernel completed another RTC sleep: 114.006 seconds in
`machine_suspend`, all eight CPUs entering s2idle, one PM success and no new
failures. The PM core recorded RTC IRQ 141. Modem, data, Wi-Fi and IMS recovered
without restarting the modem/voice service owners. Cleanup cleared the alarm
and tracing configuration and restored the automatic-suspend inhibitor.

The surviving trace records show the selected USB and UFS clocks reaching
`clk_disable_complete` before sleep. Linux also sent zero active RPMh requests
for CX, MX and MMCX before `machine_suspend`. These are positive observations
of software transitions, not proof of electrical power collapse.

The resource trace overflowed its per-CPU buffer: 3,303 of its 3,372 retained
records were RPMh requests, mostly high-frequency active bandwidth changes.
There were no rejected or truncated records, but loss makes the trace
incomplete. Missing clock transitions must not be interpreted as retained
references. The CX/AOSS/DDR firmware statistics remain zero.

The next recorder excludes active BCM bandwidth traffic while retaining
sleep/wake requests, active ARC voltage requests, selected clocks and wake
markers. C51 is retained as incomplete evidence; it does not qualify a new
power-policy change or another battery-life improvement.

### Chimera complete sleep-resource trace (C52), 2026-10-21

The narrowed recorder captured 114.957 seconds of RTC sleep with no overflow,
rejected records or truncation: 40 clock, 14 RPMh, 30 PM and 31 IRQ records.
All eight CPUs entered s2idle. PM success advanced from four to five with zero
failures. RTC IRQ 141 was recorded by the PM core; its handler ran 25.164 ms
after machine-suspend exit, explaining the conservative trace classifier's
unchanged `unattributed` result.

| Selected resources | Observed software state during sleep |
| --- | --- |
| USB master/sleep/PHY auxiliary; UFS AXI/PHY auxiliary/TX symbol; display MDP | Last pre-entry transition disabled; no enable until resume |
| TX audio core MCLK/NPL | Zero references before and after; no transitions |
| Audio hardware macro/digital-codec votes | Four references before and after; no transition to zero |
| Wi-Fi/modem PCIe masters and PHY references; DDR PCIe TBU; Bluetooth UART; camera GDSC clock | Nonzero references before and after; no transition to zero |

CX, MX and MMCX active RPMh requests reached zero before entry. Firmware
CX/AOSS/DDR collapse counters still remained zero. The complete trace establishes
these software-reference transitions, not electrical residency or the power
consumption of each resource.

Modem/data, Wi-Fi and IMS recovered, modem/voice service owners and kernel/boot
identity stayed unchanged, and cleanup restored the inhibitor and removed the
RTC alarm and temporary tracing/sleep configuration. No power policy changed.

The next source investigation is the lifecycle of the four audio hardware-vote
owners (RX, TX, VA macro and LPASS pin control). Their base drivers retain those
votes independently of stream clocks. This is a candidate explanation to
investigate, not a proven defect or authorization to force clocks off. The
qualified modem wake path deliberately retains its PCIe link; preserve it while
separating necessary retention from avoidable idle resources.
