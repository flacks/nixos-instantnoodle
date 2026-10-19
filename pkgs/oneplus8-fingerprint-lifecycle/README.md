# OnePlus 8 fingerprint lifecycle diagnostic

This manual development module identifies the board strap with stock pin bias.
An explicit `exercise_power=1` also performs one bounded power/reset cycle and
counts rising IRQ edges. It does not load a trusted application, capture a
fingerprint, or implement enrollment. It is not installed at boot.

The GPIO assignments, 2 mA drive strength, ID pull-up, IRQ bias disable, and
timings come from OnePlus project 19855 stock DT/DTBO and Android 13.1
`gf_platform.c`. ID 1 selects G5 (`gfp9608`); ID 0 selects G6 (`gfp9638`). This is
board identification, not a chip-ID response.

Before loading, verify the exact booted kernel and production configuration,
the package's undefined-symbol checks and module hash, and all four TLMM lines:
77 (ID), 23 (IRQ), 68 (reset), 125 (power). They must be unclaimed, muxed as GPIO,
input, and 2 mA. Save their decoded hardware settings. Require pull-down on all four pins; the module refuses output pins and restores
that verified baseline. Use strap-only mode first; it holds stock input biases
for ten seconds so the host can independently read the actual hardware state.
After every run, require `result=0`, unload normally, and compare pin ownership
and hardware settings with the snapshot. Do not force unload after a failure.

The retained MSM GPIO driver has no GPIO `set_config` hook, so userspace bias
flags alone do not establish the hardware bias. The module uses the exported
pinctrl group-state API. The per-pin getter returns ENOTSUPP on this group-only
controller, and the group getter misreports the pull-up argument on SoCs without
`i2c_pull_bit`. Independent debugfs register decoding is the readback authority.
No arbitrary MMIO or private kernel symbols are used.

Power testing starts with reset and power low, raises power for 30 ms, holds
reset low for 5 ms then high for 10 ms, and observes IRQ for 100 ms. An IRQ storm
is disabled at 32 events. Cleanup drains the IRQ, asserts reset, removes power,
waits 30 ms, verifies low levels, and restores input directions and biases.
If restoration fails, the module pins itself and keeps ownership; recover with
a normal reboot instead of releasing uncertain GPIO state.

Build `hydraJobs.chimera-fingerprint-lifecycle` natively on the ARM builder. The
derivation requires the production ccache wrapper, exact config, and actual
full-build symbol table, and rejects unresolved or unexpected secure/MMIO imports.
