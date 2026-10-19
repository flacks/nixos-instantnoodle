# OnePlus 8 fingerprint power owner

This opt-in development module exposes `/dev/oneplus8-fingerprint-power` to a
single privileged client. Opening it leaves the hardware unchanged. The power
on ioctl executes the already tested OnePlus 8 GPIO, strap and reset sequence.
Before testing, verify the four lines have the unclaimed input/pull-down baseline
documented in `oneplus8-fingerprint-lifecycle/board.h`.

The client must close its secure application sessions before requesting power
off. A successful app lookup must report `gfp9608` absent before board restoration
and resource release. A busy app, failed lookup or failed restoration retains
ownership and the module pin. Closing the device does not remove sensor power;
another privileged client may reopen it and retry cleanup. The open file pins
the module while the ioctl releases its additional hardware ownership reference.

After a fully powered session, verified app shutdown and board restoration
allow another explicit power-on without unloading the module. No retry starts
automatically. Failed initialization retains the one-attempt limit until an
explicit module reload; incomplete cleanup retains ownership and blocks reuse.
After uncertain secure-world completion, follow the checked transport's recovery
requirement. Do not force-unload a retained module. App clients must cooperate
with this exclusive power owner; arbitrary privileged loaders are outside that
coordination contract.

This remains a diagnostic board implementation with explicit OnePlus 8 wiring,
baseline assumptions and an IRQ storm cap. It is not yet an upstream Device Tree
binding or a production fingerprint driver. The source uses kernel formatting,
and the new kernel files pass strict `checkpatch.pl`. Native Kbuild uses the
exact checked kernel and persistent ccache, with full-build symbol verification.

`test.py` checks the actual ownership logic with GPIO and SCM doubles, including
exclusive access, capability checks, abandoned clients, a loaded app, lookup
errors, initialization failures and retryable cleanup.

`test-board.py` exercises the actual power sequence and interrupt handler over
64 simulated sessions, then checks that a storm within one session still trips
the 32-interrupt cap. Resetting the counters before each IRQ registration avoids
mistaking accumulated normal interrupts from separate sessions for a storm.
