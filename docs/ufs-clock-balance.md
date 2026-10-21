# Qualcomm UFS clock-reference leak

Chimera's C47 measurement showed no useful difference between screen-off idle
(about 1.38 W) and 594 seconds of sustained `s2idle` (about 1.37 W). Subsequent
read-only inspection found the UFS controller's clock enable counts increasing
despite runtime suspend: over 20 seconds, the AXI, AHB, UniPro and TX-symbol clock
counts rose from 1918 to 1921. Fifteen of the 41 samples reported the controller
as runtime-suspended while those references remained held.

The deployed source lacks upstream commit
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
