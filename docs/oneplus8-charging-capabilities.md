# OnePlus 8 charging capability and ownership map

Author: Jean Lucas <jean@4ray.co>

Updated: 2026-11-14

This records evidence for the approved adaptive-current/PD/Warp work. It is
not an electrical rating or a hardware-qualification result.

## Current implementation

The reviewed Mobile change `019a220e` adds a 1.5 A fixed-5 V input step with
the existing 1 A battery allowance. The default maximum remains 1.8 A input
/ 2 A battery. Explicit source budgets, temperature entry/retention, both cutoffs,
selector readbacks, old-current drain, watchdog and sleep guards still apply.
This source has passed actual-C tests, independent review and a native
production-derived aarch64 module build. Physical 1.5 A qualification and
deployment remain separate.

Mobile commit `a2c9f538` and configuration commit `436b6a94` additionally
implement an explicit 3 A input profile at fixed 5 V. It passed source review,
actual-C tests, the userspace/Nix contracts, and native module/DTB compilation.
Physical qualification remains outstanding. The 3 A option does not raise
the 2 A battery allowance or the 1.8 A
early-boot intent, and it does not change the normal 1.8 A default.

The lower rate at a charge threshold is independent of source rounding.
An inactive charging cycle intentionally uses the lower holding policy.
The below-reserve boot proof still requires effective input >=1.8 A; this
intermediate step does not relax that requirement.

| Mode | Evidence | Current conclusion |
| --- | --- | --- |
| Default/legacy USB | Existing BC1.2 and gadget-current policy | Keep its existing budgets; do not promote based on connector shape. |
| Explicit 5 V / 1.5 A Type-C or PD | Complete source contract plus new serialized rate-owner tests | Source implementation ready; qualify hardware separately. |
| Explicit 5 V source with >=1.8 A | Existing guarded 1.8 A input / 2 A battery implementation and accepted trials | Preserve the accepted envelope; source capability is a ceiling, not measured draw. |
| Explicit 5 V / 3 A Type-C or PD | Stock board specifies 3 A USB input and its single-cell PD branch requests 5 V / 3 A; an optional matching Linux profile is implemented | 15 W connector ceiling to qualify. Still at most 2 A battery current; no physical 3 A acceptance yet. |
| Higher-voltage PD, including 9 V | Generic PMIC capability and generic selection code exist; board-specific stock policy has additional restrictions | Unqualified. Do not advertise or request it merely because the adapter or generic PMIC lists 9 V. |
| Warp Charge 30T | OnePlus specifies 5 V / 6 A; stock MCU/charger code exists | Separate negotiated path, currently disabled in Linux. Do not treat it as a 9 V PD mode. |

## Practical target with ordinary USB-C accessories

The evidence supports prioritizing a 5 V / 3 A (15 W) connector ceiling with
ordinary USB-C accessories. A 65 W adapter can serve that mode if it offers
5 V / 3 A; its 65 W nameplate does not cause the phone to accept 65 W. A
laptop port needs an explicit sufficient current advertisement or PD contract;
its USB data-speed generation alone is not a power budget.

Connector power is different from battery charging power. With the present
2 A battery limit, a cell at 4 V receives at most approximately 8 W. Conversion
losses and the running phone consume additional input power. The stock board
also lists a 3 A battery FCC limit, but raising our battery limit would need
its own source, thermal and charging qualification; the optional 3 A input
profile does not do that.

There is no board-specific evidence here that justifies promising about 30 W
from standard higher-voltage PD. That remains an unresolved hardware/policy
question, not an enabled mode. Warp implementation is deferred in favor of
ordinary USB-C charging; its source research remains recorded below.

## Ordinary PD trace

Pinned Android 10 source is OnePlusOSS kernel
`cad09e061ef6cf689a4a1e54d27562e0f042236a`. Its policy engine initially
selects the first safe 5 V source PDO. Generic sink capabilities include
9 V, and a userspace PDO-selection interface exists. Those generic paths
do not prove the selected OnePlus 8 board should use 9 V.

Newer OnePlusOSS SM8250 modules/device trees are pinned at
`01fb3921e0f57c338c95f9bcbe1a9938821c7e6d` (13.1 OP8 release). In
`vendor/qcom/proprietary/devicetree-4.19/19821/kona-mtp.dtsi`, the charger
sets `qcom,vbatt_num = <1>` and `qcom,vooc_project = <1>`.
`charger_ic/oplus_battery_msm8250.c:oplus_chg_set_pd_config()` requests
5 V / 3 A for a single-cell device under `OPLUS_CUSTOM_OP_DEF`; the
otherwise generic branch contains 9 V handling. The exact OEM build-flag
and selected-board correspondence still need confirmation before treating
that conditional as an unconditional property of every variant.

This is evidence to prioritize the supported ordinary 5 V envelope, not
to force a higher-voltage request around the stock restriction. Generic
PMIC `low-voltage-charger` naming is also insufficient: the inspected
Android 10 flag changes the voltage-sensor path.

For any later qualified voltage transition, contain input first, program
the PMIC allowance/frequency/protections, request the contract through TCPM,
verify the contract and measured VBUS, and only then admit current. Preserve
a verified 5 V fallback. Early boot stays at its qualified 5 V policy until
that complete transition is proven.

## Warp transport and power-path ownership

Android 10 describes MCU address `0x26`, MCU control GPIO 10, switch GPIOs
50/82 and AP clock/data GPIOs 131/129. `instantnoodle.dtsi` adds the battery
variant to that node. The MCU-compatible string alone is not a silicon or
installed-firmware identity.

The Android 10 `oneplus_fastchg.c` splits two interfaces:

- I2C operations perform MCU firmware checking/programming. They are not the
  ordinary charging-message transport. A new port must not inherit its
  firmware erase/update entry points.
- Charging messages use seven incoming GPIO bits and a reply containing
  three response bits plus the gauge device-type bit, at the stock clock
  timing. `/dev/dash` delegates state handling to Android userspace. Merely
  adding that I2C compatible cannot provide Warp charging.

The newer open `oplus_vooc.c` contains the message state machine in kernel
source, including present `0x52`, absent `0x54`, gauge-read window `0x58`,
full, bad-connection and thermal events. It supplies a better porting
reference than depending on the old proprietary daemon. It still contains
many unrelated phone/protocol variants; select the actual board/MCU path.

Stock current-response codes are not ordinary SMB5 input selectors. The
older driver comments map codes to 2.5, 3.0, 3.6, 4.0, 5.0 and 6.0 A;
they must not be interpreted as a linear numeric current API. The gauge
device-type bit and installed MCU variant affect the wire protocol.

Before a high-current port is enabled, prove all of these boundaries:

- Normal/Warp path ownership is exclusive. A PMIC charge cutoff alone must
  not be assumed to isolate the external fast path.
- The adapter and required cable are positively identified. Failed or
  unexpected messages hand back to the qualified normal path.
- Gauge access is coordinated with the MCU's I2C window; stock prevents
  ordinary host gauge reads outside that window. Existing Linux gauge
  polling cannot simply run concurrently without a demonstrated contract.
- Threshold holding, cell/skin/connector limits, watchdog expiry, suspend,
  disconnect, driver removal and host failure all stop the external path
  and verify normal-path recovery.
- Installed MCU firmware is preserved. Available firmware files are
  inventory evidence, not permission or a reason to reprogram the MCU.

An offline, hash-verified owner ODM image contains identical 6,464-byte
`oplus_vooc_fw.bin` files for project directories 19821 and 19823. This
does not prove either file is the firmware currently installed in either
phone's MCU. No payload is redistributed by this repository.

## References

- [OnePlus 8 specifications](https://www.oneplus.com/global/8/specs)
- [Android 10 fast-charge driver](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/cad09e061ef6cf689a4a1e54d27562e0f042236a/drivers/oneplus/power/supply/qcom/oneplus_fastchg.c)
- [Android 10 PD engine](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/cad09e061ef6cf689a4a1e54d27562e0f042236a/drivers/usb/pd/policy_engine.c)
- [OP8 release device tree](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/qcom/proprietary/devicetree-4.19/19821/kona-mtp.dtsi)
- [Newer SM8250 charger policy](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/oplus/kernel/charger/charger_ic/oplus_battery_msm8250.c)
- [Open VOOC state machine](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/oplus/kernel/charger/oplus_vooc.c)
