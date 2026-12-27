# OnePlus 8 Warp protocol groundwork

Author: Jean Lucas <jean@4ray.co>

Updated 2026-12-26

This is a source map for the already approved
[adaptive-current/PD/Warp design](superpowers/specs/2026-11-14-oneplus8-adaptive-current-pd-warp-design.md).
It does not enable Warp or qualify a new electrical mode. The accepted normal
5 V charging path remains installed on both phones.

## What the handset can verify

One stock boot exposed the controller's application comparison window.
All 184 packaged rows matched the version 5 application shared by 19811,
19821 and 19823. This identifies the observed application on one handset.
The resident boot code and other handsets remain unverified.

The [OnePlus 8 manual](https://service.oneplus.com/content/dam/support/user-manuals/common/OnePlus_8_User_Manual_EN.pdf#page=15)
describes the original 5 V / 6 A Warp kit. The stock adapter model selects a
nominal power class. In the stock capture the battery gained an estimated
19.08 W over 69 seconds. Neither measurement bounds connector current.
The PM8150B input sensor measures the ordinary charging branch. The direct
path reaches the battery separately, and an unavailable stock current read
can appear as zero.

A supervised **ordinary** charging trial on that kit reached a median
1.986 A at 4.85 V or higher, with 9.64 W input and 7.14 W net battery
power at the 2 A step. The diagnostic returned to 500 mA. The observed
legacy port classification is shared by unrelated sources and cannot
identify the kit for automatic admission.

| Phase | Observed on stock | Evidence still needed |
| --- | --- | --- |
| Entry | The first host current reply began 2.484 s after the initial route command. The controller waits for a low switch signal before entering the current loop. | A connector current bound from before routing through the entire transition. A lower first reply cannot limit the preceding interval. |
| Stop | The final clock level preceded a route change by about 2.07 s in one run. | Time to electrical cutoff with the adapter still attached, including an interrupted exchange. |
| Gauge return | Two captures showed 60 and 25 successful host reads before the absence message. | An independent indication that the controller released the shared bus. A successful transfer or a quiet sampling window alone cannot establish ownership. |

Keep the direct path disabled until all three questions are resolved. A
faster poll of the same battery or PMIC properties cannot fill those gaps.
Preserve the stock reference for comparisons. No firmware, private traces,
board drawings or handset identities are needed in this repository.

## What the version 5 controller actually gates

The archived stock comparison covered `0x8800–0x9fff`. Its SHA-256 was
`cb08d379af14dfdd02948d2ab793960fcf2003d61d41426c0e0784c1066c5fd2`.
An offline replay followed the decoded branches from the same application.
It supplied synthetic adapter events, host replies, gauge values and ADC
readings. It tracks writes to the PA3 output latch. A latch value alone
cannot establish switch conduction, hardware timing or cable current.

### Entry

With the startup countdown exhausted and no extension active, a readiness
poll advances the adapter phase only after the host has acknowledged
the model and the controller has read the gauge. The arm flag at
`0x9322` is set earlier.
Treat the arm flag and advertised readiness as separate conditions.

In the simulated ordinary sequence, repeated readiness polls stayed pending
until the gauge step. Before the presence reply, a premature request reached
the reset helper. After the presence exchange but before model delivery,
a premature request hit the phase error at `0x8d61`. The handler at
`0x8f7a` recorded an error and returned. With an accepted local voltage
comparison, the interrupt handler could then command the switch on at
`0x8f36`. The model acknowledgement was still outstanding. The measured
stock host trace cannot tell us whether the adapter issued such a request.

The local comparison depends on two ADC readings and a cached gauge
voltage. Its cache starts at zero. This check gives no independent cable
rating. In the ordered case the foreground waits for PA3 to read low
at `0x93f6` before it enters the loop containing the first host current
request. The first reply cannot limit current before that point.

### Stop

The active stop reply commands PA3 high and records a stop flag. That
branch leaves the arm flag and a pending voltage result intact. The
completion path at `0x8f26` checks the saved result and the arm flag.
It can write PA3 low without checking the stop flag.

* In a synthetic armed session with an accepted voltage result, injecting
  a stop in each of nine gaps in a ten-part response drove PA3 high.
  If the remaining adapter events arrived, all nine completions wrote
  it low again. A later identical stop reply skipped the output write
  because the stop flag was already set.
* Without those remaining events the output stayed high over the modeled
  interval. A stop after completion also left it high. A clear arm flag
  or an out-of-range initial voltage comparison prevented the low write.
* A separate timeout path released the adapter data line and reached the
  terminal host exchange before reset. Completing a pending response there
  still depended on further adapter events after release.

These are conditional software paths. The simulation stepped between
interrupts, omitted elapsed time and assumed continued events for the
completion cases. The active-session fixture used a default dispatch
transition to revisit the ready phase. The adapter's actual state sequence
remains unknown. The recorded stock shutdown used a completed current
reply followed by a host route change, a different case.

Keep Linux on the ordinary path. Before any direct charging trial, establish
a bound from the first route transition and an independent way to interrupt
the power path that remains effective across a delayed response, timeout
and reset. Check gauge bus release separately. Seeing the model, the stop
flag or a successful host gauge read cannot substitute for those checks.

## OxygenOS 13 charger labels

On the checked project 19821 kernel, the MCU adapter-model branch in
`oplus_vooc_fastchg_func` passes the original kit's archived model code
`0x19` to `oplus_vooc_convert_fast_chg_type`. Its dispatch table returns
type 1. The driver saves that type before reporting it. The model and
the reported type convey different information.

In the matching Android framework, `OplusBatteryService` maps type 1 to
adapter class 1 and an initial wattage of zero. The non-PPS path caps this
value using the supported technology. The PPS path takes a separate power
field. A zero wattage label can therefore coexist with fast charging. The
exact HAL output and Android label during the earlier Warp run are unknown.

The vendor `ADDITIONAL_BATTERY_CHANGED` broadcast includes charger voltage,
battery current, charging flags, type and wattage. Check access and freshness
before using these fields in an ordinary Android recorder. They cannot
supply connector current or prove cutoff. Keep the
[ordinary charge measurements](oneplus8-charge-endpoints.md) separate.

## Exact reference sources

| Reference | Pinned revision | Purpose |
| --- | --- | --- |
| OnePlusOSS SM8250 Android 10 kernel | `cad09e061ef6cf689a4a1e54d27562e0f042236a` | Original board GPIO mapping and `/dev/dash` transport. |
| OnePlusOSS SM8250 Android 12.1 kernel | `8644bcf20ed7b1a7a66856fdef87ac72f8c2c4b3` | Confirms that `drivers/power/oplus` is a symlink to the separate vendor charging tree. |
| OnePlusOSS SM8250 OP8 Android 13.1 modules/device trees | `01fb3921e0f57c338c95f9bcbe1a9938821c7e6d` | Open kernel protocol handler, MCU transport, gauge coordination and project 19821 board description. |

The newer source is under `vendor/oplus/kernel/charger/` in the modules
repository. Reading a guessed `drivers/power/oplus/oplus_vooc.c` URL from the
base kernel repository returns 404; it does not mean the implementation is
unpublished. Sixteen selected newer files were downloaded at the pinned
revision and verified against their Git blob identities and SHA-256 hashes.
The adjacent [source manifest](evidence/oneplus8-warp-source-manifest.json)
records those identities without redistributing firmware or Android binaries.

These releases are references. The archived ODM image reports Android 12;
neither that image nor the Android 13.1 source proves the exact firmware
currently installed in either phone's charging controller.

## Hardware selection and GPIO ownership

The newer project 19821 `kona-mtp.dtsi:1286–1360` selects
`oplus,stm8s-fastcg` at I2C address `0x26`, firmware type `0x27` with a 6 A
comment, multistep current replies, reset GPIO 10, clock GPIO 131 and data
GPIO 129. It assigns mode switching to GPIO 82. The normal charger node
separately assigns charger identification to GPIO 50 at line 1555.

The older driver treats GPIOs 50 and 82 together as normal/fast switches.
Our accepted Linux patch `0050` owns both as output-low GPIO hogs and leaves
MCU reset alone. A future driver must replace that ownership deliberately;
requesting already-hogged GPIOs or releasing the hogs at runtime is not a
charging implementation. In particular, GPIO 50 and GPIO 82 must not be
treated as interchangeable controls merely because both are low in normal
mode.

The stock hardware-selection helper also has fallbacks: if no MCU ID GPIO
is described, it selects STM8S. A compatible string, a fallback return value
and a firmware filename are not independent silicon identification. Record
the selected board, actual available identity evidence and firmware
assumptions separately before allowing controller operations.

## Message transport and replies

I2C in the old fast-charge driver is primarily the firmware-access interface.
Ordinary charging messages use the GPIO clock/data pair. The open newer
`oplus_vooc_fastchg_func()` reads seven bits, most significant bit first.
`opchg_read_ap_data()` drives a roughly 1 ms clock-low / 19 ms clock-high
cycle for each bit, as implemented by its active/sleep helpers. Those
helpers' names are not a reliable indication of the electrical level.

For the board's multistep/default four-bit reply mode,
`opchg_reply_mcu_data()` sends three masked response bits, most significant
bit first, followed by the gauge device-type bit. It also supports other
phones' reply widths; those modes are not automatically in scope here.

| Incoming byte | Newer source meaning | Porting consequence |
| --- | --- | --- |
| `0x52` | Fast-charge present | Start a bounded negotiated session only after ownership and admission checks. |
| `0x54` | Fast-charge absent | Stop the session and verify normal-path handback. |
| `0x58` | Host may read the gauge | Open a serialized, bounded host gauge-read window, then close it before replying. |
| `0x5a` | Normal-temperature full | Leave the fast path; do not substitute this for the user's charge threshold. |
| `0x53` | Low-temperature full | Context depends on feature/version; do not import unrelated BCC behavior blindly. |
| `0x59` | Bad connection | Leave the fast path. |
| `0x5c` | Temperature over limit | Leave the fast path. |
| `0x5d` | Battery-to-board connector temperature fault | Leave the fast path. |
| `0x5b` | Adapter firmware-update event | No updater is permitted in this port; reject the session through the normal-return path. |
| `0x5e` | Adapter model follows | Interpret the following byte in model context, not as an ordinary event. |

The newer default multistep table is
`{1500, 2000, 3000, 4000, 5000, 6000}` mA for response codes 1–6.
It differs from the older driver's current comments. These are candidate
protocol meanings, not permission to request these currents. The gauge type,
firmware family, feature flags and message context still matter.

The newer code derives the gauge bit from its identified gauge: its
`bq27541_hw_config()` distinguishes BQ27411 from BQ27541-family devices.
Our board uses the Linux BQ27411 binding; do not hard-code a bit from the
stock DTS node's generic BQ27541 name.

No universal reply means "reject." For example, `0x2` can acknowledge one
message and select a current level in another. The older writer also has
unmasked shifts absent from the newer main reply routine. An unknown frame
must trigger the defined stop/handback transition, not an invented generic
response. Any wire encoder must reject unsupported values and widths before
toggling a GPIO.

## Gauge access is a required integration boundary

During an admitted fast session, the stock code normally sets
`allow_reading = false`. On `0x58` it permits host gauge reads, obtains fresh
telemetry, disables the normal charger, closes gauge access, and sends the
response. Its gauge driver returns cached readings outside those windows.

The Linux source used by the accepted kernel has several independent gauge
read entry points: periodic work, property reads that refresh after five
seconds, external-power notifications, and direct voltage/current property
reads. Disabling the periodic polling parameter alone cannot establish
exclusive MCU access. A per-device transaction gate must cover all bus
transactions and drain any admitted transaction before the ownership change.

The existing PMIC audit also relies on fresh gauge readings. It must not
mistake a cached value for a fresh protective measurement or attempt a gauge
read after ownership has passed to the MCU. The controller, gauge and PMIC
need an explicit common contract for freshness, failure and handback.

## Firmware preservation

Read-only extraction from an already archived, hash-verified ODM image found
the following generic OS payloads. No controller memory was read or written.

| ODM project directories | Size | SHA-256 of `oplus_vooc_fw.bin` |
| --- | --- | --- |
| 19811, 19821 and 19823 | 6,464 bytes each | `0b112a52b870148a43a87c4a8980a9fe1ab2e989c3e915eb72deac08ae97f06a` |
| 19065 | 6,566 bytes | `2f6ee17c15d8f5807385654fcb7a2ba0c2efcc20bb11caa23866d1e36f13605b` |

The files start with an OEM `FwUp` container header. Treat them as update
containers. The later stock capture matched the 184 application rows of
the 19821-family package and found zeros in the eight unlisted rows.
This comparison covers neither the resident boot code nor the container
header. The 19065 fallback matched none of its 187 rows on that handset.

Two misleading stock interfaces must stay out of a firmware-preserving port:

- The Android 10 component's version string comes from the uploaded firmware
  blob, not an independent controller readback.
- Newer `stm8s_get_fw_verion_from_ic()` invokes `stm8s_fw_update()` in
  power-off-charging or charger-reboot modes. In its other branch it resets
  the MCU into firmware access and writes a read-address pointer before
  reading. It is not a harmless general-purpose version query.

Do not copy probe-time update scheduling, `fw_check_then_recover`, the
firmware upload device, `/proc/fastchg_fw_update`, MCU erase/program commands
or adapter updater into the port. Available firmware files do not establish
that an update is necessary. The initial driver must operate with preserved
installed firmware or decline the session.

## Normal charging and host failure

Stock watchdog expiry marks fast charging inactive, makes host gauge reads
possible, then schedules normal-route switching and controller sleep. The
newer normal message paths refresh a 25-second watchdog; the older driver
uses 15 seconds. Neither value is automatically a safe monitoring period
for a new implementation.

The port must preserve the existing PMIC protections and keep the external
fast path contained until its state is known. PMIC charge-disable alone is
insufficient evidence that an MCU-controlled battery path has stopped.
After a fault, watchdog expiry, threshold hold, detach or owner loss, verify
the relevant switch state and acceptable measured current before resuming
ordinary PMIC charging. If return cannot be proved, keep the session in a
contained fault state rather than declaring recovery.

Unqualified Warp must not run through system suspend or early root unlock.
The accepted 5 V charging policy remains responsible in those states until
a separately qualified controller-monitoring and ownership contract exists.

## Ordered implementation boundaries

1. Add the per-gauge transaction gate and freshness contract, initially unused
   by normal configurations. Verify property, poll, external-power and direct
   read paths, in-flight drain, failure and return. A global polling toggle
   or an I2C adapter lock held across MCU activity is insufficient.
2. Add the board-specific controller and explicit PMIC ownership contract,
   with a normal-only initial state, current GPIO ownership retained until a
   deliberate opt-in, and no firmware updater. Test all admission failures
   and normal handback before adding an electrical trial.
3. Port the narrow four-bit multistep protocol, contextual adapter identity,
   watchdog and stop behavior against the pinned reference. Keep unsupported
   widths, unknown firmware families and unqualified current levels rejected.
4. Prepare a bounded hardware trial and exact source/firmware assumptions,
   with external-path stop evidence and a verified normal return. Hardware
   approval must identify the permitted current, cable, adapter, timeout
   and cleanup. Repeat the trial on a second handset before wider rollout.

Focused checks must exercise the actual driver/gauge code, including races
at property reads and gauge-window closure. Compile ARM only natively on
native ARM builders using the production ccache preflight. No source-only check
qualifies a controller variant, battery-current level or physical cutoff.

## Primary source links

- [Android 10 fast-charge transport](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/cad09e061ef6cf689a4a1e54d27562e0f042236a/drivers/oneplus/power/supply/qcom/oneplus_fastchg.c)
- [Android 12.1 charging-tree symlink](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/8644bcf20ed7b1a7a66856fdef87ac72f8c2c4b3/drivers/power/oplus)
- [Project 19821 board description](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/qcom/proprietary/devicetree-4.19/19821/kona-mtp.dtsi)
- [Open protocol handler](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/oplus/kernel/charger/oplus_vooc.c)
- [GPIO transport and hardware selection](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/oplus/kernel/charger/vooc_ic/oplus_vooc_fw.c)
- [STM8S firmware-access implementation](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/oplus/kernel/charger/vooc_ic/oplus_stm8s.c)
- [Stock gauge implementation](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/oplus/kernel/charger/gauge_ic/oplus_bq27541.c)
