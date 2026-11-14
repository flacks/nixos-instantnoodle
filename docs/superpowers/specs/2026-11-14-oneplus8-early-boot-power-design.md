# OnePlus 8 early charging and power-aware boot admission

Author: Jean Lucas <jean@4ray.co>

Status: owner approved design and source implementation on 2026-11-14, against
original SHA `3cb7aa8fa7c68a2bd9debcfb82250f6ffcfc003212b348068b74a8a49acd0164`.
No deployment authority.

## Intent

Make the configured higher-current charging mode available throughout the initramfs low-battery wait. Automatically continue normal boot below 5% when verified external power and stable battery readings support startup. The owner explicitly chose automatic admission rather than a manual “Boot now” button.

This extends the accepted stage-2 charging policy. Its source and native image are already reviewed, but that image intentionally starts with a 900 mA request and the existing boot gate requires 5% plus 3.6 V. No rollout of that image has occurred. Its baseline artifacts remain retained.

## Current boundaries

Mobile NixOS `boot/lib/hal/boot_battery.rb` admits boot initially only when capacity and voltage meet the configured limits. After holding, it requires the recovery readings for ten seconds. Attachment prevents unplugged poweroff; neither current nor source capability participates in admission. `boot/init/tasks/boot_battery.rb` gates normal root unlock/mounting and switch-root, while leaving USB recovery available.

The shared public policy requests 900 mA or 1.8 A only after stage 2. The charger driver already owns fixed-5 V source qualification, 1.8 A input / 2 A battery allowances, thermal hysteresis, watchdog AFP, charge accounting, charging thresholds and sleep protection. Its `input_current_limit` reports the configured register limit; `current_max` reads the effective AICL status. Those values are distinct from the Type-C source's advertised current.

## Approaches

1. **Recommended: kernel-owned startup intent, existing gate extended.** Put the configured requested ceiling in the selected DTS. The driver validates this intent and feeds its existing source/thermal policy from startup. The initramfs reads the resulting power state to decide admission. This covers the low-battery wait, root-password entry and recovery without a separate early controller or Python runtime.
2. **Early userspace helper.** Include the existing Python ceiling helper and its runtime in the initramfs and arrange invocation after charger binding. This reuses its identity checks but adds a pre-root runtime dependency and a new registration/readiness boundary. It also starts later than driver initialization.

The first approach is the builder's recommendation, not an owner-selected implementation detail. Approval of this document selects it.

## Charging behavior

- Add an optional, narrowly validated boot-request property to the SMBX driver/binding. Missing property retains the existing board request, at most 900 mA.
- The only new allowed request is the already-qualified 1.8 A ceiling. It requires the complete paired higher-current DTS, the correct PMIC, representable register values and all three protections: watchdog AFP, held-current accounting and charging sleep monitoring.
- Keep the initial hardware input inhibit and normal source/thermal qualification. The property selects intent, never a raw register override. Weak or absent sources, failed readings, temperature limits and faults still produce lower current or inhibit.
- Higher mode selects this boot intent. Standard mode selects the normal request. Generic defaults remain disabled. User-selected standard mode is not promoted to higher mode during boot.
- Stage 2 retains its module-bound policy and driver-registration lifecycle. A repeated same-mode startup request remains idempotent through the existing driver state machine; this must be verified explicitly.
- Use DTS/boot configuration rather than another kernel argument. Crystal's existing image already uses the full 511-byte OEM command budget.

## Boot admission

Keep the current battery-only path: at least 5% and at least 3.6 V; recovery after a hold uses the existing ten-second stability interval.

Add a device-scoped external-power path for the higher-current profile. It may admit below 5% only after ten seconds of valid samples showing all of:

- a valid, present system battery with voltage at least 3.6 V;
- the exact configured charger online and healthy, with active charging and positive net battery current;
- measured charger input voltage within 4.5–5.5 V;
- both the programmed input ceiling and effective AICL limit at least 1.8 A;
- the configured higher mode and a matching supported driver/DTS capability.

A charger rating or advertised PDO is insufficient. Preserve coherent before/after power-state checks and bound each capture to two seconds. The expected poll interval is five seconds; readiness needs at least three qualifying samples spanning ten seconds, with no gap over ten seconds. A lost source, voltage sag, lower AICL result, fault, stale capture or missing required reading resets external-power readiness. Invalid percentage alone may be bypassed only when battery presence, voltage, temperature/current and all external-power evidence are valid; unknown power or voltage never admits this route.

The existing 3.6 V value remains a software startup floor, not a claim about the PMIC's hardware undervoltage cutoff. This proposal does not lower it. Existing kernel voltage/temperature limits and all hardware cutoffs remain active. The waiting screen should report whether it is awaiting battery reserve or usable external power, without duplicating driver control.

## Source and configuration wiring

Mobile NixOS:

- Extend the family kernel patch/binding series with the optional boot-intent field and actual-C parser/startup tests.
- Add a default-normal OnePlus 8 hardware option selecting boot request 900000 or 1800000 microamps. The higher choice requires the paired hardware opt-in.
- Export exact patch/capability metadata for the public captured-kernel adapter.
- Extend `modules/initrd-battery.nix`, `boot/lib/hal/boot_battery.rb` and the task/UI labels with a default-off external-power admission configuration and testable power samples.

Public configuration:

- The shared charging mode feeds the hardware boot request. Higher mode enables the qualified external-power admission route; standard/disabled defaults retain current behavior.
- Extend the existing charging kernel adapter without losing voice/recovery wrappers. It must handle both late higher selection and late return to standard: add/remove only the owned boot-intent DTS delta, deduplicate it, and report truthful selected capabilities.
- Preserve the ordinary paired-DTS opt-in, root unlock fallback, boot geometry, per-device USB configuration and persisted desktop settings.
- Keep unrelated configuration switches from reapplying live policy. No polling daemon, forced PD voltage, STATUS1 recovery loop or charging-threshold change.

## Verification and physical scope

Before implementation: complete the builder check and obtain approval of this design/source extension. Source work includes focused regressions, native ARM builds and local integration. Publication, phone import, partition/profile writes and reboots remain separate.

Test RED→GREEN on reconstructed C for absent/valid/invalid boot intent, missing guards, warm/weak/missing source, source changes, failed reads, removal/sleep transitions and repeated same-mode request. Verify no higher programming precedes the existing physical admission checks.

Exercise Ruby policy/readers with real temporary sysfs fixtures: normal 5% admission, below-5% strong-source admission, advertised-only/low-AICL rejection, sag/disconnect/fault/staleness reset, unknown percentage versus missing power data, signed current, timing boundaries and standard mode. Run the actual MRuby/runtime task tests, not only host-Ruby syntax tests.

Evaluate early/late higher and higher→standard constructor transitions, both phone profiles and older-source refusal. Verify generated early intent, unchanged command budget and packed configuration. Every kernel realization requires the exact production persistent-ccache gate; compile ARM only on Ideal/Pyrocene with local jobs disabled.

Physical qualification starts on Chimera at a healthy charge level. A separately approved test image can raise only the soft capacity threshold to exercise the external-power branch on real hardware, then restore the normal 5% next-boot image/profile without another reboot. This avoids deliberately emptying the phone. Preserve the existing boot-confirmed normal fallback throughout: the elevated-threshold test generation must not become the confirmed fallback. Select a normal 5% next-boot image/profile after the check, retaining the previously confirmed normal generation until the new normal image is itself confirmed. It proves branch wiring and early power availability; actual near-empty reserve behavior remains a separate, explicitly disclosed physical boundary. Crystal follows after its standard-rate skin-sensor validation. Test packets must name all boot/profile writes and conditional restoration; no prior grant is reused.

## Open builder calls

The builder may choose the exact property/option names, helper extraction and test layout, provided the ownership and timing above remain explicit. If effective AICL cannot establish usable headroom during initramfs operation, stop and report that evidence rather than substituting advertised current. Any lower battery-voltage floor or broader weak-source admission needs a separate design decision.
