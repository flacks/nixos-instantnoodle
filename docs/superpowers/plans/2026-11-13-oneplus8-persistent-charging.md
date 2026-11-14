# Shared Persistent Charging Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the qualified higher-current ceiling a shared opt-in stage-2 policy without duplicating the driver's safety decisions.

**Architecture:** A default-off Mobile NixOS option selects the qualified paired DTS properties. A small public-config helper binds to the selected/loaded charger module and makes one requested-ceiling transaction. A device-owned oneshot applies standard/higher mode once at coldplug or charger-driver registration; kernel source/thermal/sleep callbacks retain authority afterward.

**Tech Stack:** NixOS modules, systemd/udev, Python standard library, existing SMBX driver and actual-C regression fixtures, native ARM builders.

**Spec:** `docs/superpowers/specs/2026-11-13-oneplus8-persistent-charging-design.md` (owner-approved original SHA `38ce3c20`).

## Global Constraints

- Fixed 5 V; request only 900000 or1800000 microamps, higher battery allowance2000000 microamps.
- Kernel/pre-unlock startup remains900mA; no changed temperature thresholds, watchdogs, accounting or charge thresholds.
- Public checkout: `nixos-instantnoodle`, branch `feat/oneplus8-charging-policy`, based on public masterb1a0929. Workspace locations belong only in the ignored execution ledger.
- Mobile checkout: sibling `mobile-nixos`, branch `feat/oneplus8-charging-policy`, based on local Mobile master682fdf27.
- No phone operations or source publication. Author all changes Jean Lucas <jean@4ray.co>.
- ARM onlyIdeal/Pyrocene, local jobs0. Any kernel realization must prove production persistentccache first.
- Generic defaults remain off. Keep task22Doing; separate source, native, integration and hardware evidence.

## Review Focus

- A selected new kernel with an older live module must cause zero writes (Task2).
- Thermal/source-limited readback must not cause repeated higher requests (Task2).
- An absent device must not stall boot; a new registration must reapply policy (Task3).
- An unrelated configuration switch must not rewrite a later lower request (Task3).
- A successful setter followed by a verification error must report failure and only attempt a proven standard compensation (Task2).

## Task1: Optional paired hardware support

**Files:** Mobile `devices/oneplus-instantnoodle/charging.nix`, device `default.nix`, family `default.nix`, kernel `default.nix`, new `patches/0107-arm64-dts-qcom-instantnoodle-higher-current-opt-in.patch`; public `tests/charging-hardware.nix` and `tests/default.nix`.

**Interfaces:** `mobile.hardware.charging.oneplus8HigherCurrent` boolean, false by default; kernel argument `higherCurrentCharging`; passthru `features.qcomSmbxHigherCurrent` (compiled support) and `features.qcomSmbxHigherCurrentDtb` (selected paired DTS).

- [ ] Write public actual-evaluation contract extending `base.eval` with the hardware option. Require the disabled kernel to omit0107, the enabled kernel to include exactly one0107 and report both capabilities; assert no new boot argument and unchanged900mA source property in the applied DTS.
- [ ] Evaluate with the exact local Mobile worktree override and observe RED for the missing hardware option.
- [ ] Implement the default-off per-device option and family argument/metadata wiring. Append the optional DTS patch using the already-qualified canary delta, retaining original author attribution.
- [ ] Observe GREEN for enabled/disabled evaluation. Reconstruct/apply the optional DTS without fuzz; compare driver source unchanged, validate paired properties and run actual-C and binding checks. Existing schema script must accept an explicit optional DTS fixture without weakening ordinary-no-opt-in coverage.
- [ ] Commit the coherent Mobile hardware layer and public contract with RED/GREEN evidence recorded.

## Task2: Module-bound ceiling helper

**Files:** public `pkgs/oneplus8-charging-policy/policy.py`, `test_policy.py`, `module_note.py`, `default.nix`.

**Interfaces:** `Sysfs(root=Path('/sys'), writer=os.write)` reads the complete real identity and uses only the fixed charger input attribute. `apply_mode(sysfs, expected_note: bytes, mode: str) -> dict` returns requested/effective state; a refusal raises a typed error with compensation result. CLI accepts standard/higher and immutable note; runtime sysfs root stays fixed. Packaging can accept a fixture note for offline checks; production derives it from the selected kernel.

- [ ] Write tests using a complete temporary sysfs tree with real DT bytes, driver/module links and note/parameter files. Inject only the privileged kernel write/read fault boundary. Assert exactly one1800000 request with a valid identity and lower900000 readback; mismatched/empty note and missing/incorrect capability produce zero writes.
- [ ] Run host unittest and observe RED for the missing production helper.
- [ ] Implement identity, bounded reads, fixed request values, complete-write detection and separate requested/effective reporting. Require identity immediately around fixed attribute access; do not expose an arbitrary runtime sysfs path.
- [ ] Add RED/GREEN cases for every missing protection parameter, mismatched driver/DT, absent/removing device, invalid mode, short write, EBUSY, failed readback and compensation identity loss. Compensation is at most one900000 request and never STATUS1; original failure remains failure.
- [ ] Package the helper and exact note extraction from a single qcom_smbx module. Support existing compressed module formats with pinned build tools; reject absent/multiple/empty notes. Run the same suite in host and native builds.
- [ ] Commit helper and meaningful tests; record exact native package inputs separately from any hardware claim.

## Task3: Shared module and device lifecycle

**Files:** public `system/mobile/oneplus8/charging.nix`, its default import, `tests/charging-policy.nix`, test wiring, public charging documentation.

**Interfaces:** `mobile.oneplus8.charging.enable` false; `mode` enumstandard/higher (higher default only when enabled). Enable selects Task1hardware and asserts AFP/hold/sleep support. Task2helper receives the selected kernel note. Unit `oneplus8-charging-policy.service`; exact power-supply alias from a narrow udev rule.

- [ ] Write evaluated contract tests: generic disabled has no unit or hardware delta; enabled standard/higher have same helper identity and different requests; omitted safeguards fail assertions; unrelated module changes produce byte-identical units; selected kernel/module identity changes update the binding.
- [ ] Observe RED for the missing public options/unit.
- [ ] Add shared module and package wiring. Device-owned udev coldplug starts for already-present boot devices; BindsTo/After the stable device alias stops the oneshot on removal. Avoid pulling a nonexistent device into multi-user boot. No retry/resume hook, timer or persistent inhibitor.
- [ ] Explicit mode changes may restart the policy; stop/disable requests standard only with proven target identity. Unrelated changes leave the unit stable. Keep kernel rate control below this module.
- [ ] Run GREEN contracts, helper suite and generated-unit verification. Exercise the unit sandbox against a synthetic sysfs namespace on the development host, never real charger attributes; record any unavailable namespace proof as a limitation rather than a pass.
- [ ] Document opt-in, mode semantics, lower actual rate, early-boot behavior, source-pin requirements and later UI boundary. Commit the public source layer.

## Task4: Review, native verification and local integration

**Files:** plan ledger, artifact reports under `oneplus8-higher-input-20261112-v1/runtime-preparation/persistent-policy-v1`, XWiki/Obsidian/Vikunja updates; source commits only.

- [ ] Run complete relevant existing actual-C/DTS checks plus public contract checks against the frozen Mobile feature commit. Run formatting and diff checks; inspect every result.
- [ ] Freeze exact source changes and obtain one independent whole-change review of both repositories. Address material findings with focused RED/GREEN tests; do not invent new hardware authority.
- [ ] Build and inspect native ARM helper/note artifacts with explicit Ideal/Pyrocene builders and maxjobs0. Bind its exact packaged source, expected note, tests and architecture. Reuse the already-qualified matching kernel for helper validation if no new kernel is realized; do not claim that proves a new optional DTS kernel/image build.
- [ ] For any full candidate build, first prove the exact production kernel derivation uses ccache; compile only natively. Inspect the actual DTS/module/note/units in the resulting image before proposing a phone packet.
- [ ] Integrate only reviewed commits into clean canonical local branches with ancestry/ref checks. Do not silently push or make an unpublished input appear remotely reproducible; preserve the old lock until the publication boundary is resolved.
- [ ] Update tracking and present concrete source/native results and remaining image/hardware qualification. No phone action is part of this implementation approval.

## Self-review and execution decision

All spec sections map to Tasks1–4. Task1capability names feed Task3assertions;
Task2note input and fixed CLI feed Task3unit. Driver electrical decisions remain
unchanged in every task. Native implementation is selected for these dependent
steps under the owner's source-implementation approval; no additional execution-
method approval is needed. Follow-up hardware approval remains separate.
