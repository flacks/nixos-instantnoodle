# Early-boot power implementation plan

The [design](../specs/2026-11-14-oneplus8-early-boot-power-design.md) describes
a guarded 1.8 A input request at boot and external-power admission below the
soft capacity threshold. Standard mode keeps its 900 mA request.

1. Carry the startup request through the kernel device tree. Validate the
   paired current limits, skin sensor and protection features before recording
   request intent. Use the existing rate state machine for weak, warm, missing
   and changing sources. Generic boot configuration gains no kernel argument.
2. Sample the charger before and after reading the battery. Require a healthy
   charging battery, at least 3.6 V cell voltage, 4.5–5.5 V input, programmed
   and effective input current of at least 1.8 A, and positive net charging
   current. Each sample must finish within two seconds. At least three distinct
   samples must span ten seconds with no gap above ten seconds. Invalid or
   stale data resets the stability window.
3. Propagate standard/higher intent through `charging.nix` and `charging-kernel.nix`.
   Check early and late opt-in, missing upstream features, repeated selection
   and reversal on a captured voice kernel. Inspect the packed configuration,
   module identity and 511-byte OEM command-line limit on the built image.
4. On a healthy battery, an elevated *test-only* capacity threshold can
   exercise the external-power branch while retaining the confirmed normal
   fallback. Restore the normal 5% image after the test. This checks branch
   selection. Actual near-empty reserve behavior requires separate measurement.
