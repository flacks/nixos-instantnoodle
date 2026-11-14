# OnePlus 8 adaptive input current, USB PD and Warp charging

Author: Jean Lucas <jean@4ray.co>

Status: proposed source-work design. No new phone experiment or installation is
authorized by this document. The existing guarded 5 V policy remains installed.

## Intent and order

Finish useful, reliable charging before returning to Waydroid integration. The
owner prioritizes higher-voltage USB PD and Warp, and asks whether 1.5 A sources
need separate work or are merely being limited by the charge thresholds.

There are two independent restrictions today:

- The source-current selector rounds a 1.5 A budget down to 900 mA. Even an
  actively charging, cool phone cannot select 1.5 A through that selector.
- The higher-rate selector also falls back when battery charging is inactive.
  Both phones were observed at 79%, with the 75/80 limits, zero battery current
  and 900 mA input limits. Increasing charging current is unnecessary in that
  holding state.

The proposed order is a shared current-control foundation, verified ordinary
USB-C/PD capability, then the separate Warp path. This follows the owner's
PD-then-Warp priority; implementation details below are recommendations for
review, not claims that the owner has already approved a new electrical mode.

## Grounded baseline

The current public configuration is `fdf59a62`; Mobile NixOS is `4fd4a702`.
Normal profiles request up to 1.8 A input at fixed 5 V, with a separately guarded
2 A battery-current allowance. Current may be lower for the source, thermal
state, charge threshold, sleep transition or input-current regulation.

The current implementation resides in the Mobile NixOS SM8250 charger patch
series, especially `0051`, `0052`, `0104` and the boot-intent additions, with
configuration and the identity-bound helper in this repository's
`system/mobile/oneplus8/charging*.nix` and `pkgs/oneplus8-charging-policy`.

The reviewed stock source is OnePlusOSS
`android_kernel_oneplus_sm8250@cad09e061ef6cf689a4a1e54d27562e0f042236a`.
It is evidence for design, not proof that every regional board can operate at
every voltage supported by the generic PMIC library.

- OnePlus specifies Warp Charge 30T as **5 V / 6 A** for this phone. Warp and
  higher-voltage PD are separate protocols and paths.
- Stock `pm8150b.dtsi` advertises generic 5/9 V sink capabilities. The stock PD
  policy initially selects the first, safe 5 V PDO. Neither fact establishes a
  qualified 9 V contract on our IN2017 boards.
- Stock `kona-oem.dtsi` describes the fast-charge MCU at I2C address `0x26`,
  enable GPIO 10, USB-switch GPIOs 50/82 and AP clock/data GPIOs 131/129. Its
  driver is `drivers/oneplus/power/supply/qcom/oneplus_fastchg.c`.
- The `op,low-voltage-charger` property changes voltage-sensor selection in the
  inspected driver. Its name alone is not evidence that 9 V is forbidden.
- The stock instantnoodle battery configuration references 2 A normal battery
  current and separate skin-temperature policies. A source advertising 3 A
  does not establish either a 3 A battery-current allowance or measured 15 W.

Primary references:

- [OnePlus 8 specifications](https://www.oneplus.in/support/spec/oneplus-8)
- [Stock MCU and charger description](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/cad09e061ef6cf689a4a1e54d27562e0f042236a/arch/arm64/boot/dts/vendor/qcom/kona-oem.dtsi)
- [Stock PD policy](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/cad09e061ef6cf689a4a1e54d27562e0f042236a/drivers/usb/pd/policy_engine.c)
- [Stock charger library](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/cad09e061ef6cf689a4a1e54d27562e0f042236a/drivers/power/supply/qcom/smb5-lib.c)
- [Stock fast-charge driver](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/cad09e061ef6cf689a4a1e54d27562e0f042236a/drivers/oneplus/power/supply/qcom/oneplus_fastchg.c)

## Approaches

1. **Recommended: one shared policy, staged protocol enablement.** Add the
   missing current step within the existing voltage/current envelope, trace and
   qualify ordinary PD, then add the MCU-controlled Warp path. Keep source
   capability, requested ceiling and actual operation distinct. Reuse the
   existing thermal, threshold, watchdog and sleep protections.
2. **Negotiate higher voltage first.** This does not fix the 1.5 A selector and
   requires a demonstrated board voltage envelope plus PMIC transition support.
   Changing sink PDOs alone would leave source, measurement and protection
   behavior inconsistent.
3. **Port Warp first.** This can target the OEM's largest charging capability,
   but introduces another power-path owner, firmware identity and cable/adapter
   handshake before the ordinary-current foundation is complete.

The first approach is the proposed technical choice. All three desired features
remain in scope; there is no promise of an unsupported voltage or a particular
measured power before qualification.

## A. Complete adaptive current selection at 5 V

Add 1.5 A as an actual input step for an adequately advertised, non-legacy 5 V
source. Initially retain the 1.8 A maximum input and 2 A maximum battery current.
Use the existing 1 A battery-current fallback at the intermediate input step;
do not confuse source current with battery current.

The current selector, higher-rate preparation, physical-admission checks and
thermal-hysteresis ownership must agree about the intermediate step. Adding a
case to the rounding function alone is insufficient: the existing rate selector
otherwise clamps input to its ordinary 900 mA ceiling.

Retain the existing cool-entry/warmer-exit rules, coherent supplier snapshots,
verified cutoffs, old-current drain, hardware selector readback and watchdog
deadline. Budget reductions and disconnects must lower current before release.
Inactive charging still uses the existing lower holding path. Legacy/default
USB budgets must not be promoted by guessing from the connector shape.

Keep the normal 5% boot reserve and existing below-reserve admission unchanged.
A 1.5 A source alone must not satisfy the current 1.8 A external-power boot proof.
The actual below-5% test remains deferred as the owner requested.

## B. Finish ordinary USB-C / PD capability

First build a board-specific capability matrix from the stock configuration,
PMIC path, USB/charging switches and available existing stock evidence. If a
physical stock observation is needed, prepare it on Chimera with an exact
read-only recorder and a normal-return path. Do not interrupt Crystal's primary
Signal setup to obtain this evidence.

The matrix distinguishes ordinary 5 V Type-C current, fixed 5 V PD, candidate
fixed 9 V PD and programmable/proprietary modes. For each, record the advertised
capability, selected contract, PMIC programming, measured VBUS and current,
battery current and qualification status. A generic silicon register or an
advertised adapter PDO is not board qualification.

Support the greatest ordinary charging mode justified by that evidence, using
separate input-current, input-power and battery-current limits. Do not assume
that a 5 V / 3 A adapter means this design should immediately draw 15 W.

Before any higher-voltage request, implement and test a coherent transition:
hold/isolate affected input paths, program the applicable PMIC voltage allowance,
frequency and protection limits, request the supported fixed contract through
TCPM, verify the resulting contract and measured VBUS, then release only the
permitted current. On refusal, timeout, source change or invalid measurement,
retain cutoff or complete a verified return to the qualified 5 V path.

Existing 5 V-only checks must be replaced by explicit qualified voltage profiles,
not removed. Reject unqualified PPS/AVS/higher-voltage modes. Audit detach,
role changes, USB data, suspend/wake monitoring and threshold holding in each
supported profile.

Early boot initially remains on the qualified 5 V path. If a later stage enables
higher voltage before root unlock, its boot-admission proof must compare verified
usable power and the selected voltage profile rather than blindly retaining a
1.8 A threshold intended for 5 V. That change requires its own focused evidence.

If evidence does not establish higher-voltage operation on this hardware, record
that limitation and finish its supported ordinary charging envelope. The builder
must not invent a 9 V rating to satisfy the requested feature name.

## C. Port Warp as a coordinated hardware path

Identify the installed MCU variant, existing firmware, protocol and required
adapter/cable detection from the stock implementation and board evidence.
Preserve the installed MCU firmware. Do not automatically run the OEM firmware
updater or perform erase/program operations as part of charging support.

Use a kernel-owned MCU/protocol driver and an explicit ownership boundary with
the PMIC charging policy. Model detection, negotiation, active charging,
derating, threshold hold, disconnect/fault and verified normal-path handback.
Verify the relevant GPIO/mux state and all charging paths at those transitions.
Standard PMIC cutoff alone must not be treated as stopping an external Warp path.

Port the handshake, heartbeat/watchdog behavior, adapter/cable qualification,
battery/skin/connector temperature rules and loss-of-host behavior. Permit only
current levels supported by the identified hardware and completed qualification.
The 5 V / 6 A specification is a capability target, not an initial test setting.

Suspend and pre-unlock charging need demonstrated ownership/monitoring behavior.
Until that exists, an unqualified state must fall back through verified normal
charging. Keep automatic firmware updates and unqualified protocol combinations
disabled.

## Configuration, controls and preservation

Keep all hardware and protocol code shared by Crystal and Chimera. Private
configuration supplies policy and operator data, not duplicated driver logic.
New unqualified voltage/Warp capabilities default off until acceptance.

Preserve user charging thresholds, CPU/GPU power mode, radio choices, APNs,
encrypted-root keys, normal image retention and unrelated-switch continuity.
Android removal and installer/recovery qualification remain deferred.

After the charging modes are qualified, expose requested charging policy and
actual limited operation distinctly in the intended GNOME Power integration.
Charge speed, charge threshold and system power profile remain separate controls.
Use a persisted, authorized intent interface; a configuration switch must not
silently replace an in-session user choice. Do not show an advertised protocol's
maximum watts as measured battery power.

## Verification and physical handoff

Use focused tests against the patched C for intermediate-step selection,
hysteresis, transitions, source changes, failed programming/readback, thresholds
and old-current drain. Verify USB and MCU transport/ownership at their real
integration boundaries. Existing lower budgets and source rejection remain
regressions that must pass.

Build ARM only on Ideal/Pyrocene through the exact persistent-ccache-qualified
production output. Bind reviewed sources to the realized module, DTB, initrd,
helper identity and OEM boot-argument limit. Prefer one qualified image per
completed change over repeated physical experiments with changing assumptions.

Prepare concrete bounded Chimera trials and fallback before requesting physical
handoff. Target the changed charging behavior; do not repeat touch/PIN/call
checklists unless evidence requires them. Roll accepted shared changes to Crystal
afterward. Higher-voltage and Warp tests require explicit electrical profiles,
measured input/battery evidence and verified cleanup; source tests alone do not
qualify those hardware modes.
