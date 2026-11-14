# OnePlus 8 explicit 5 V PD input profile

> For agentic workers: REQUIRED SUB-SKILL: Use superpowers:executing-plans inline for the approved source implementation.

**Goal:** Provide an explicit, unselected 3 A input capability at fixed 5 V, retaining the existing 2 A battery ceiling, 1.8 A boot request and all protections. Existing configurations keep their 1.8 A ceiling.

**Architecture:** Extend the existing serialized charger owner and shared declarative policy. A hardware ceiling of 1.8 A or 3 A controls supported input steps; it is independent of the battery FCC threshold. The identity-bound helper validates the selected ceiling against the actual device tree. No second charging owner, new voltage request, GPIO operation or boot parameter.

**Tech Stack:** Ordered kernel C/DTS/schema patches, Mobile NixOS options/metadata, shared Nix module and Python one-shot policy, actual-C fixtures, Nix contract tests and native ARM module compilation.

**Spec:** Approved adaptive-current/PD/Warp design `1151f682`, SHA `dabe4df96c860aac7e31c1b609068fff117df6e4e8f8a42c641e0d35cea7a946`. New grounded evidence: OnePlusOSS modules/device-tree revision `01fb3921e0f57c338c95f9bcbe1a9938821c7e6d`, board 19821 `kona-mtp.dtsi` declares USB ICL 3 A and PD input 3 A, one battery, and charger overvoltage/recovery thresholds 5.9/5.5 V. Higher-voltage PD remains unqualified and disabled.

## Global Constraints

- Source-only approval remains in effect. No phone install, reboot, current request or MCU command.
- Preserve default 1.8 A hardware/runtime limit, 1.8 A early-boot intent, battery FCC <=2 A, thresholds, power mode, radios, existing keys and fallback.
- Input steps above 900 mA require the existing skin/cell entry/retention checks and verified cutoff/drain/readback/watchdog owner. A 3 A ceiling must still select the accepted 1.8 A /2 A battery pair on a weaker source.
- Legacy/default USB budgets do not increase. Reject >5 V, active programmable contracts, unknown sources and >3 A advertisements.
- The 3 A declaration is a stock-supported test ceiling, not measured draw or completed physical qualification. Do not select it in either normal phone profile.
- All kernel realization uses the exact production-derived native ARM toolchain, persistent ccache and Ideal/Pyrocene with max-jobs 0.
- Commits use Jean Lucas <jean@4ray.co>; isolated Mobile/public worktrees share the slug `pd-5v-current-profile`. No external publication without the normal handoff.

## Review Focus

Probe and early-intent validation must accept exactly the supported hardware ceilings, not arbitrary current. Maximum input and battery FCC must remain independent. Extended voice-kernel transformations must deduplicate/remove the optional 3 A DTS delta and preserve defaults through repeated application. Helper compensation must retain exact owner/DT/module identity. No 3 A intent may leak into early boot or ordinary configurations.

### Task 1: Driver, schema and Mobile hardware capability

**Files:** Mobile `devices/oneplus-instantnoodle/charging.nix`; family `default.nix`, `kernel/default.nix`; new `0111` driver/schema and `0112` optional DTS patches; existing higher-current C/probe/schema tests.

**Interfaces:** `oneplus8InputCurrentCeiling` is enum 1800000/3000000, default1800000, requiring the higher-current opt-in when3A. Kernel args/metadata carry this ceiling plus its owned optional DTS delta. Boot intent remains1800000. Actual C keeps FCC2A whenever a qualified input step is at least1.8A; source steps1.5A/1.8A/2A/3A never exceed the actual/requested budget.

1. Add actual-C tests first for 3 A probe/boot intent, literal current budgets around2A/3A, weaker sources under3A capability, sensor/failure/drain/holding/sleep and higher-voltage rejection. Run and inspect expected RED failures.
2. Extend the existing owner and validation in one follow-on driver/schema patch. Add the explicit optional DTS delta, Nix option and metadata. No normal profile selects it.
3. Run the complete actual-C charging fixture, selected/unselected schema contracts and Nix option assertions; inspect patched source with zero-fuzz application. Expected GREEN with old profile behavior retained. Commit the source slice.

### Task 2: Shared declarative and helper integration

**Files:** public `system/mobile/oneplus8/charging.nix`, `charging-kernel.nix`, `system/mobile/sm8250-kernel-fixes.nix`, `pkgs/oneplus8-charging-policy`, `tests/charging-hardware.nix`, `tests/charging-policy.nix`.

**Interfaces:** `mobile.oneplus8.charging.maximumInputCurrent` enum1800000/3000000 defaults1800000, passed to hardware and the identity-bound helper. In higher mode only runtime intent uses the chosen limit. Early boot remains1800000. Validate ceiling against matching driver/DT metadata; fail if the source lacks support. Preserve existing helper call defaults.

1. Add Python behavior tests and Nix contracts before implementation: explicit3A request/compensation, mismatched hardware denial,1.8A default, mode-standard stop, early request unchanged, idempotent voice transformation and reversal to1.8A. Watch RED.
2. Implement the option/helper/transform without changing normal configurations. Run Python suite and focused Nix checks, then commit.

### Task 3: Native verification and review

1. Compile/link the exact patched driver with production config and native ccache on Ideal/Pyrocene. Check actual source SHA and module architecture.
2. Obtain one fresh-context independent review of both committed source slices and evidence. Important corrections get a failing regression before a fix; run affected suites afterward.
3. Record source readiness and remaining physical qualification in task22 Doing, project notes and memory. Prepare a concrete phone trial only after image and final checks are available; do not execute it under source-only authority.
