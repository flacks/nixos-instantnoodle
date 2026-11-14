# OnePlus 8 Early Boot Power Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [x]`) syntax for tracking.

**Goal:** Apply the configured guarded charging intent before root unlock and admit automatic boot below 5% when measured external power and battery conditions qualify.

**Architecture:** An optional kernel/DTS startup request feeds the existing SMBX rate state machine. The existing MRuby battery gate gains a default-off power-admission path. Shared Nix wiring selects the request and gate without changing unrelated services or the command line.

**Tech Stack:** C/kernel patch series, DT bindings, Nix modules/constructors, MRuby, actual-C and runtime fixtures, native ARM builders.

**Spec:** `docs/superpowers/specs/2026-11-14-oneplus8-early-boot-power-design.md`, owner-approved original SHA `3cb7aa8fa7c68a2bd9debcfb82250f6ffcfc003212b348068b74a8a49acd0164`.

## Global Constraints

- Fixed 5 V; only the existing 1.8 A input / 2 A battery allowance. Preserve all source, temperature, voltage, watchdog, accounting, threshold and sleep protections.
- Standard/missing startup request remains at most 900 mA. Generic external-power admission remains disabled.
- External admission: battery voltage at least 3600000 microvolts; charger voltage 4500000–5500000; programmed and effective AICL limits at least1800000; healthy active charging and positive net current. Capture at most2s; at least3 samples spanning10s, no gap over10s. Unknown power/voltage or failed conditions reset readiness. Battery presence and temperature must be valid; unknown percentage alone may be bypassed.
- Keep existing 5% battery-only path and its recovery timing; do not lower the3.6V software startup floor.
- No additional kernel arguments; retain exact boot/root/USB/fallback bindings and standard-mode user intent.
- All changes authored Jean Lucas <jean@4ray.co>. ARM only Ideal/Pyrocene, local jobs0; exact production persistent-ccache proof before any kernel realization.
- Scope is source/tests/native builds/local integration only. No phone import, control writes, image/profile selection, reboot or publication.
- Public branch `feat/oneplus8-early-boot-power` extends562da3ba; sibling Mobile branch extendsab1453d9. Machine paths belong only in the ignored execution ledger.

## Review Focus

- An isolated or malformed startup property must fail before a higher-current hardware write (Task1).
- Repeated same-mode stage2 request must preserve the driver's existing qualification and protections (Task1).
- Advertised strong power with a lower actual AICL result must not release the gate (Task2).
- A stale, duplicate, disconnected or widely spaced sample must not complete the stability window (Task2).
- A captured higher kernel later extended to standard must remove only the owned startup-intent patch, without losing voice/recovery wrappers (Task3).

## Task1: Guarded kernel startup intent and hardware selection

**Files:** Mobile `devices/oneplus-instantnoodle/charging.nix`; family/kernel `default.nix`; new `patches/0108-power-supply-qcom-smbx-boot-current-request.patch` (driver and binding), `0109-arm64-dts-qcom-instantnoodle-boot-higher-request.patch`; new kernel `tests/verify-boot-input-request.py`; existing higher-current verifiers.

**Interfaces:** option `mobile.hardware.charging.oneplus8BootInputCurrent` enum900000/1800000 default900000; new driver property `qcom,boot-input-current-microamp` supports only explicit1800000 (absence uses board default); pure configuration helper `smb_apply_boot_input_request(struct smb_chip *) -> int`, invoked after paired-property validation while input remains inhibited; capability `features.qcomSmbxBootInputRequest`; owned patch metadata `qcomSmbxBootInputDtbPatch` and selected value `qcomSmbxBootInputCurrent` outside boolean features.

- [x] Add an actual reconstructed-C regression for the missing helper. Observe RED for missing source support.
- [x] Add the optional request validator: require correct SMB5/source/paired limits/skin provider and all three protections; set only request intent. Include property presence in the existing early fail-closed inhibit condition. Observe valid/absent/malformed/read-error/missing-guard RED→GREEN, with request unchanged on refusal and no register writer in the parser.
- [x] Exercise startup intent through existing real admission functions for weak/warm/missing sources and repeat same-mode requests. Run inherited driver fixtures; update verifier CLI only as needed without weakening the ordinary DTS check.
- [x] Add hardware option and conditional DTS selection. Assert1800000 requires higher capability. Run ordinary and optional binding/DTB checks and strict checkpatch on the new patches; no new command parameter.
- [x] Commit this coherent Mobile layer with source proof. Expected: parser/admission fixtures pass; missing/standard selection omits0109; higher includes it once.

## Task2: MRuby power samples and boot admission

**Files:** Mobile `modules/initrd-battery.nix`, `boot/lib/hal/boot_battery.rb`, `boot/init/tasks/boot_battery.rb`; `tests/boot-battery-policy.rb`, `boot-battery-runtime.rb`, `boot-battery-tasks.rb`, `boot-battery.nix`.

**Interfaces:** `bootBattery.externalPower` default-off configuration: charger identity, input/voltage thresholds and fixed default timing above. Preserve `Reader.new(battery, inputs, root)` compatibility; add optional external configuration and clock arguments. Enabled reads add `external_power` evidence with eligibility, capture duration and monotonic sample time. `Policy#step(sample, now)` keeps :boot/:wait/:poweroff and exposes admission reason for status/UI.

- [x] Add strong-power below5% cases that fail under the present hard-capacity policy; observe RED.
- [x] Implement coherent charger-before/battery/charger-after reads using actual AICL `current_max`, not a source advertisement. Parse signed gauge current; require valid present system battery, temperature, voltage and charger health/status. Keep old three-field read shape when disabled. Observe fixture GREEN.
- [x] Implement independent external readiness state: three unique, fresh samples over10s, reset on any failed/unknown power condition or gap>10s. Preserve initial battery-only boot and the existing held-capacity path. Add all exact boundaries and rejection cases, including unknown percentage with complete valid power evidence.
- [x] Add the reason to `/run/boot/battery-gate.json` and waiting labels. Verify source-appropriate text and unchanged deferred mounts/unlock/recovery behavior.
- [x] Run host Ruby fixtures and actual MRuby loader/task/runtime check in `tests/boot-battery.nix`; expected all scenarios pass without skips. Commit Mobile admission layer.

## Task3: Shared mode propagation and captured-kernel contracts

**Files:** public `system/mobile/oneplus8/charging.nix`, `charging-kernel.nix`, `system/mobile/sm8250-kernel-fixes.nix`; `tests/charging-policy.nix`, `charging-hardware.nix`; charging documentation and source results.

**Interfaces:** `mobile.oneplus8.charging.applyDuringBoot` defaulttrue when opted in; hardware selection1800000 only for enabled higher mode, otherwise900000. Higher early mode enables external gate for exact OnePlus charger. Existing stage2 helper/ABI unchanged. Unsupported older source refuses early opt-in clearly; an explicit stage2-only selection stays available where supported.

- [x] Write early/late higher, higher→standard, repeated-apply and unsupported-source contracts; observe RED.
- [x] Forward configured intent and external admission defaults. Extend existing apply adapter to add/remove only its owned0109 delta and preserve all wrappers/passthru. Keep0107 paired capability and generic defaults coherent.
- [x] Observe GREEN for both directions and exact patch counts. Ensure unrelated service text remains stable and neither phone gets an extra boot argument. Evaluate real production profiles from the frozen fleet baseline before any realization.
- [x] Run complete relevant public checks against new Mobile plus the previous-pin generic compatibility case. Update docs, commit exact source snapshots for review.

## Task4: Independent review, native build and local integration

**Files:** ignored plan ledger; separate early-boot-power artifact directory; Vikunja22/XWiki/Obsidian/memory updates.

- [ ] Freeze exact source identities in both repositories. One fresh-context whole-change reviewer checks C startup ordering, property rejection, read coherence, timing and both constructor directions. Fix material findings with focused RED→GREEN tests.
- [ ] Integrate reviewed source commits into clean canonical local branches; verify ancestry and unchanged remote refs. No push.
- [ ] Evaluate exact production kernel; prove persistentccache and matching normalized config before native object/full-kernel realization. Build helper/note, MRuby and normal5% image natively; inspect actual packed config, module identity and≤511-byte command.
- [ ] Prepare a separate healthy-battery elevated-threshold test image only after normal-source verification. Preserve the existing confirmed normal fallback; never promote the test threshold into confirmed fallback. Any physical grant must name both trial and normal next-boot writes and its one-reboot bound.
- [ ] Update tracking with implementation/build versus physical acceptance kept separate. Present the concrete reviewed phone packet only after all required build/binding gates; no source grant is a physical grant.

## Execution ruling and self-review

Execute inline under the owner's explicit design/source approval and the established native method; do not ask for a second execution-method or plan approval. Tasks1–3 share exact interfaces above, so no parallel implementer is needed. Task4 retains the independent whole-change review. Every spec requirement maps to the corresponding task; the five review focus cases each have an owning regression. Hardware qualification and publication remain separate.
