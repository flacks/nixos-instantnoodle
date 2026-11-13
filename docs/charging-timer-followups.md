# Charging timer follow-ups

Author: Jean Lucas <jean@4ray.co>

The Chimera charging-suspend trial made one higher request and one real sleep,
then restored the lower rate. Its independent cleanup service completed twice.
The retained next-deadline property moved back by almost the measured 20.472235 s
sleep interval after the first completion. The original 590 s downgrade still ran
on time within its 600 s envelope; repeated cleanup only reduced current.

The exact deployed systemd 261 source contains the recomputation fixed upstream
by commit `5f2d15abf492f08feb7e72d5594503966d8481e5` (PR #42952). A source-excerpt C
regression using the captured activation/deadline and clock gap predicts the extra
scheduled deadline at 35107.173698 s, consistent with the later successful cleanup
at 35107.344381 s. The local patch code diff is identical to upstream, with explicit
original attribution. The patch preserves cached one-shot deadlines after their
first trigger, while repeating timers and new activation cycles still recalculate.

The preferred approach is this narrow upstream backport on the existing 261
baseline. A full systemd upgrade broadens the rollout, and disabling wake timers
would remove the independent charging downgrade's wake protection. Neither is
needed. The shared OnePlus 8 module selects the patched package for 261.x; newer
major versions remain untouched. A 261 maintenance release already carrying the
fix intentionally produces a patch failure so this temporary carry is reassessed.

The regression compiles the actual timer scheduling block and actual
`usec_shift_clock` function with controlled clocks. It covers the observed sleep,
no sleep, pending sibling deadlines, repeating timers, a new activation, clock
change, boot/startup timers and the deadline boundary. It is source arithmetic
coverage; it does not replace a real PID 1 suspend test.

No charging limit, threshold, thermal guard, power profile, radio or idle setting
changes. No new kernel is required. Native ARM compilation uses only Ideal or
Pyrocene with local jobs disabled. No phone deployment, restart, sleep or current
request is authorized by this source preparation.

A separate preconnect observer rejected a frame without saving it. Its old cause
cannot be reconstructed. Future observation must durably save the raw returned
snapshot and any read error before interpreting eligibility or validation; failure
must still deny admission. That observation fix does not relax hardware checks.
