# OnePlus 8 charge reporting and early termination

On one project 19821 handset, OxygenOS 13 continued charging past the
point where Linux had stopped on two earlier cycles. The stock percentage,
Android's Full status and the end of measured battery current occurred at
different times. Keep those events separate when diagnosing an early stop.

## A full label below 100%

One phone on external power reported 93%, zero battery current and
`Not charging`. UPower 1.91.6 published the same percentage together with
`Fully charged` on the battery and the display device. It normally treats
pending charge at 90% or higher as full. GNOME Settings uses this state
for its label.

The [phone daemon patch](../pkgs/upower-instantnoodle/charge-state.patch)
preserves pending charge below 100% on `bq27411-0`. The label then reads
`Not charging`, and Phosh shows the percentage without a charging bolt.
The driver can still explicitly report full. Other batteries retain the
upstream rule. This change only affects reporting. To diagnose why a
charge stopped, compare current, power input, charge limits and charger
state separately.

## Ordinary wall charger, December 26

The phone used the same USB-C PD charger and cable as the Linux tests.
The stock recorder used a partial wake lock. It saw AC power but had no
access to the negotiated contract, PMIC readings or raw gauge percentage.
Times start at the first AC sample. Positive current means net charge into
the battery. The counter is the Android charge counter.

| Event | Elapsed | Level | Voltage | Net current | Counter |
| --- | ---: | ---: | ---: | ---: | ---: |
| Wall power detected | 00:00 | 76% | 4.188 V | −146 mA | 2321 mAh |
| First 80% | 05:20 | 80% | 4.386 V | +1100 mA | 2435 mAh |
| First 96% | 49:24 | 96% | 4.421 V | +291 mA | 2836 mAh |
| First 100%, still Charging | 50:09 | 100% | 4.421 V | +288 mA | 2840 mAh |
| First Full | 51:15 | 100% | 4.421 V | +281 mA | 2845 mAh |
| Start of sustained zero current | 66:46 | 100% | 4.424 V | 0 mA | 2909 mAh |
| Recorder stopped | 134:14 | 100% | 4.339 V | 0 mA | 2909 mAh |

The 7,897 wall readings spanned 8,054 seconds with a maximum gap of 1.05 s.
The counter gained 588 mAh. Trapezoidal integration over actual timestamps
gave 587.04 mAh. On this build the recorded current values were in mA with
discharge positive despite the API field name. Check sign and scale on each
build before comparing. Both measurements depend on the phone's gauge.

The display visited every percentage. From 80% to the first 100% it took
44 min 48 s and gained 405 mAh. The last four points took only 44.87 s and
4 mAh. A further 69 mAh arrived during the next 16 min 38 s, including
64 mAh after Full. The last 3,972 samples showed zero current with no
counter change. Capture ended before unplugging. A later stock history
entry still on AC showed 2944 mAh. The missing interval prevents assigning
a final cutoff time or total charge to this session.

## Interpreting stock status

In the matching boot image, `oplus_chg_update_ui_soc` keeps the gauge,
smoothed and displayed levels separately. A charging path raises the
display by one point every two updates. At a displayed 100%, a separate
path can set the battery-full flag after twelve eligible updates. The
attached worker normally schedules a rounded five-second delay. The
observed 10–12 s steps and 66 s delay fit these paths. The trace cannot
establish which branches ran.

The normal profile requests 4435 mV through the SMB5 battery profile vote.
Other votes and protections can lower the effective setting. The software
full check has separate normal parameters of 4385 mV and 220 mA. One
branch counts six qualifying updates. Current stayed at or below 220 mA
for the last 27.56 s before the zero readings. Only battery telemetry was
available during this interval.

After sleep a discharge path can catch up to the smoothed level by up to
one point per completed ten minutes asleep. A separate low-voltage check
normally starts below 2% and can keep the display at 1%. This charging
trace provides no evidence about a sudden low-battery drop.

## Voltage at similar battery current

Take stock wall samples within 10 mA of +970 mA and the last ten stable
charging samples before each Linux stop. All twenty Linux readings fall
in that band. Voltages below are the reported battery values. The Linux
PMIC voltage is a separate channel.

| Run | Samples | Median current | Median voltage | Median temperature | Display |
| --- | ---: | ---: | ---: | ---: | ---: |
| OxygenOS, still charging | 32 | +970 mA | 4.392 V | 28.5 °C | 81% |
| Linux, Maximum Charge | 10 | +968 mA | 4.357 V | 31.6 °C | 81% |
| Linux, 75/80 | 10 | +969 mA | 4.357 V | 31.2 °C | 73% |

The 35 mV difference matches the difference in configured float voltage.
Widening the band to ±20 or ±30 mA leaves these medians unchanged. The
stock voltage property reads a cached field. The stock run was cooler,
and its effective PMIC setting was unavailable. This comparison suggests
checking both voltage channels during taper. It cannot establish why
the PMIC terminated.

## Same external voltage at two current settings

The optional finish trial lowered the battery current setting from
1000 to 500 mA when the external gauge reached 4.340 V. USB input remained
limited to 1.5 A during both active steps. Both trials stopped at the
requested 80%. The two earlier hardware terminations occurred at very
different percentages, but the gap between the voltage readings was
similar at the same current.

At a net battery current of 970 ±30 mA the PMIC read a median 45.2–45.5 mV
above the external gauge across the four runs. At 470 ±30 mA the two
trials gave 23.1 and 23.2 mV. Within each trial, compare only external
millivolt values observed at both settings. Give each voltage level equal
weight after taking the median gap at each setting. The median reduction
was 22.52 mV across 18 levels in the first trial and 22.16 mV across 32
levels in the repeat. Using ±10 or ±50 mA kept the reductions within
22.0–22.6 mV.

The lower setting left more room below the PMIC float setting in these
runs. The matched readings were all at or below 4.318 V on the external
gauge. Neither run observed the lower setting at the 4.357–4.358 V of
the earlier stops. Starting voltages, temperatures and timing differed.
The 73% repeat had already passed 73% before the lower step took effect.
These observations do not justify adjusting the reported percentage
or raising float.

## Maximum Charge with both capacity estimates

On December 26 the same handset ran the installed charging policy at
0/100 with extra BQ27411 readings and the normal 1000 mA taper limit.
The regular USB-C PD source advertised 5 V and 3 A throughout the wall
interval. The phone started at 73%, 3.950 V and 32.0 °C. These starting
conditions differed from the stock run. Times start at the first sample
with that supply present.

* At 21 min 24 s the external gauge first reached 4.340 V with charging
  enabled. The level was 83% and the PMIC read 4.385 V.
* At 24 min 32 s the PMIC reported termination (0x45) at 84% and 32.2 °C.
  It read 4.404 V while the external gauge read 4.359 V. The enable bit
  stayed set for three readings. Gauge current went from +968 mA before
  the event to +714 mA at the first reading and zero one second later.
* The driver logged the early stop and the first clear enable bit followed
  1.50 s after the first 0x45. Charging stayed off for the rest of the
  recording. The 80% policy was inactive. The status shows the order of
  events but cannot identify the internal termination criterion.

At 970 ±30 mA after five seconds at a stable setting, the PMIC read a
median 45.2 mV higher across 1,529 samples. Two PMIC voltage samples
were unavailable after the stop. All 3,003 external gauge snapshots were
valid. The longest interval between readings was under 0.505 s.

From attachment through the first 0x45, remaining capacity rose from
2155 to 2518 mAh (+363 mAh). Integrating signed battery current over
those same timestamps gave +363.47 mAh. Nominal available capacity rose
by 334 mAh. Over the following 30 s the corresponding changes were
−1 mAh, −0.88 mAh and +14 mAh, with the percentage steady at 84%.

At every sample the change in remaining capacity stayed within 1.62 mAh
of integrated current since attachment. Nominal capacity dropped 25 mAh
in half a second during a brief input pause at 78% and rose 15 mAh in
half a second after termination at 84%. The gauge percentage held steady
across both changes.

Rounding 100 × remaining / full up reproduced the gauge percentage in
every snapshot. At termination this was 2518 / 3001, giving 84%.
Substituting nominal available capacity gave 2969 / 3001, or 99% rounded
up, and failed to reproduce the gauge percentage throughout this run.
The cached Linux percentage trailed the fresh gauge reading by one point
in 59 samples. Neither percentage jumped by more than one point. This
checks consistency within the gauge. It cannot establish usable capacity
or explain a low-battery drop.

## Maximum Charge with a 500 mA finish

On December 27 the same phone used the same charger, cable, 0/100 policy,
voltage setting and BQ diagnostics. The diagnostic reduced the battery
current limit at 4.340 V. The USB input limit stayed at 1.5 A during the
active steps. On attachment the phone showed 74%, 3.993 V and 30.4 °C.

* At 12 min 56 s the external gauge reached 4.340 V at 81%. It reported
  2421 mAh remaining and +968 mA. The PMIC read 4.385 V. The selector
  changed two seconds later with charging off. Charging resumed ten
  seconds after that at the 500 mA limit.
* Both sensors were available for 1,343 settled pairs at 970 ±30 mA
  and 4,496 pairs at 470 ±30 mA. The median gaps were 45.07 and 23.62 mV.
  Comparing the 73 shared levels from 4.268 to 4.340 V gave a median
  reduction of 21.73 mV. One PMIC shadow mismatch at the higher setting
  was omitted from voltage statistics. All current samples were retained.
* From the first settled reading at or above 4.359 V until termination,
  net current integrated to +60.64 mAh over 461 s and remaining capacity
  rose 61 mAh. Voltage dipped back below 4.359 V briefly. The 1000 mA
  run had added only 0.52 mAh over the corresponding two seconds.
* At 51 min 04 s hardware reported 0x45 at 92%, 29.5 °C and +474 mA.
  The PMIC read 4.404 V and the battery gauge read 4.380 V. The final
  taper state had lasted 5.5 s. Charging was disabled 1.50 s later and
  stayed off through the recording. The phone resumed drawing USB power.

The 6,185 wall readings show a 502 mAh increase in remaining capacity
through the first stop. The integral over the same interval gave
501.09 mAh. Across the full window, changes in remaining capacity stayed
within 1.36 mAh of integrated current. Nominal capacity rose 36 mAh in
half a second after termination while remaining capacity held steady.
Rounding 100 × remaining / full up matched every fresh gauge percentage.
The gauge read 2720 / 2987 mAh at termination. The displayed percentage
changed by at most one point per sample.

The slower run ended 202 mAh higher than the 1000 mA run. It started
63 mAh higher on attachment, took 26 min 32 s longer to terminate and
peaked at 31.0 °C versus 33.4 °C. At the first enabled 4.340 V reading
it had 47 mAh less remaining. From that point the slower run gained
299 mAh in 38 min 08 s, versus 50 mAh in 3 min 08 s. Differences in
initial state, load and temperature limit attribution. The traces measure
charge entering one battery. They do not measure usable runtime.

At +470 ±10 mA the 96 corresponding OxygenOS readings had a median
battery voltage of 4.413 V, temperature of 25.4 °C and displayed level
of 90%. The final ten steady Linux readings before termination had medians
of +473 mA, 4.380 V, 29.5 °C and 92%. Stock was cooler and its PMIC reading
was unavailable. Both Linux Maximum Charge trials still terminated early.
Keep the lower step experimental and preserve all hardware stops.

## December 27 · A 75–80% stop and ordinary app use

The same phone as the first Maximum Charge comparison rose from 75% to
80% on an ordinary 5 V, 3 A PD connection. The highest observed external
voltage during charging was 4.339 V. The phone stopped at the threshold,
settled at 79% after 5.5 seconds and drew power from USB again after
15.5 seconds. No hardware termination was observed. A 500 mA selector
with the charger off did not establish that a lower charging step had
occurred. The driver reads voltage independently of the recorder.

During the hold, USB input was limited to 900 mA. Actual input approached
that ceiling (at least 880 mA) in 142 of 361 samples during three minutes
of Maps and music in Firefox. The PD contract remained unchanged and
USB stayed online. The phone drew some power from the battery as well.

| Interval during the hold | Mean USB input | Mean battery contribution | Net battery change |
| --- | ---: | ---: | ---: |
| First 30 seconds of the app sample | 3.62 W | 1.45 W | −2.99 mAh |
| Following 150 seconds | 3.61 W | 0.32 W | −3.25 mAh |
| Three minutes together | 3.61 W | 0.51 W | −6.24 mAh |
| One minute after locking | 1.87 W | <0.01 W | −0.003 mAh |

Power estimates use the voltage and current measured at each input.
The readings include the phone's background work and recorder. The
gauge's remaining capacity fell 7 mAh in the three minutes. The displayed
percentage stayed at 79%. This load did not take the phone to 75%, so
a restart on the same connection remains unverified. The recorder
stopped twice during the later idle hold. The two fragments have an
11.52-second gap. The app and idle windows above are uninterrupted.
A larger USB input budget during hold needs separate qualification
with charging disabled.

The same wall charger advertised 5 V and 3 A after the phone returned
to the installed kernel. All 24 settled samples showed Type-C 3.0 A
with no PD contract. During the earlier app test the port reported
PD_PPS. In both modes the driver's inactive charging path limits USB
input to 900 mA. Record the negotiated mode on every boot and keep
input current separate from the 500 mA battery finish setting.

## December 27 · Maximum Charge on a second battery

This phone kept the 0/100 policy on the same ordinary wall supply and
cable for both trials. Compare from the first loaded external gauge
reading of 4.340 V with the 1 A setting. Both crossings occurred at 82%.
The installed driver had no extra capacity snapshots. The experimental
boot added read-only diagnostics and a lower late charging limit.

| Observation | Installed 1 A finish | Experimental 500 mA finish |
| --- | ---: | ---: |
| Net current at the crossing | +984 mA | +991 mA |
| Battery temperature at the crossing | 26.8 °C | 26.1 °C |
| Elapsed time to first enabled hardware stop | 122.1 s | 2045.9 s |
| Integrated battery current over observed intervals | +33.06 mAh | +274.07 mAh |
| Reported percentage at hardware stop | 83% | 100% |
| External gauge voltage at stop | 4.351 V | 4.375 V |
| PMIC voltage at stop | 4.407 V | 4.405 V |

The trial changed the battery setting with input and charging off.
The pause lasted 10.0 seconds and the active USB limit stayed at 1.5 A.
A recorder interruption at 83% left 7.07 seconds unmeasured. The sum
excludes this gap. Both sides showed +492 mA. The remaining 2038.8
seconds of observations include the pause. The measurements support
additional charge on this run. They cannot predict the gain on another
cycle or establish usable battery capacity.

### The percentage rose faster than the charge

Later, in 580 uninterrupted readings over 289.7 seconds, fresh state of
charge rose from 84% to 100%. No adjacent increase exceeded one point.
Both nominal and remaining charge rose from 3219 to 3806 mAh while
estimated full charge stayed at 3810 mAh. Integrating the battery
current over those same readings gave only +39.12 mAh.

The preceding 394.76 seconds had shown a 53 mAh increase against
53.44 mAh of integrated current. One second after the first fresh 100%
reading, both counters rose another 19 mAh to 3825 mAh. For the next
1060 seconds they stayed between 3824 and 3827 mAh while another
143.96 mAh entered the battery according to the current readings.
Using the remaining counter in place of nominal capacity would preserve
both the rapid rise and the plateau on this phone.

The charger input readings provide a separate cross-check. USB supplied
about 0.32 Wh during the rise. Adding 587 mAh at the observed battery
voltages would require about 2.5 Wh at the battery alone. Even the full
15 W contract could supply only 1.21 Wh over that period. The gauge
revised its estimate. The rapid change was already visible in its
registers before the desktop showed 100%.

Linux first reported Full at +492 mA and 4.332 V. The PMIC still
reported state 3. It took another 1057.2 seconds and +143.55 mAh to
reach hardware termination (0x45). Battery current reached zero 2.0
seconds later. The enable bit stayed set through the initial 30 seconds
of follow-up. At 100%, Maximum Charge lets hardware terminate normally.
A hardware stop below target triggers a separate early termination hold.

A separate 15-minute recording started 31.5 seconds after the stop,
leaving a 1.45-second gap after the first recording. Every fresh
percentage in those 1800 readings remained at 100%. USB stayed online,
and measured net battery charge changed by −0.25 mAh. The final remaining
estimate was 3826 mAh, above the 3810 mAh estimate of full charge.
This trial did not reproduce the drops seen about ten minutes after
some previous stops. The gauge still showed 100% just after unplugging
and the installed system showed 99% after a normal restart.

The diagnostic identified a checksum mismatch in the gauge configuration
read at startup. Both transfers completed. The driver discarded the
invalid block. This observation does not establish a cause for the
correction. A similar rapid rise occurred on the installed system before
the experiment. Keep the finish experimental, preserve the hardware
stops and avoid rescaling percentages from these readings.

### Reporting current at 100%

The reporting change in mobile-nixos `3b54a6f4` uses positive current
for Charging and negative current for Discharging on the BQ27411. At
zero current, Full requires both 100% and the gauge's full flag.
The percentage and capacity level still describe the gauge estimate.
The charger continues to enforce its own limits.

Replaying the recorded current and percentage through both kernel
versions covered 3,988 samples with an exported percentage of 100%.
The full flag was inferred from the exported capacity level. The
battery and charger readings were sequential.

| Observations at 100% | Samples | Previous status | Revised status |
| --- | ---: | --- | --- |
| Positive current before hardware termination | 2,113 | Full | Charging |
| Residual positive readings at and just after termination | 4 | Full | Charging |
| Zero current | 1,831 | Full | Full |
| Negative current | 40 | Discharging | Discharging |

All 40 discharge observations retained their direction, including
brief draws while still plugged in. This was an offline replay. It
does not show when a live desktop will refresh or predict termination.

The phone's [Phosh battery manager patch](../system/mobile/oneplus8/patches/phosh-battery-flow.patch)
uses the lightning bolt only when UPower reports Charging. Adwaita
names its top charging icon `battery-level-100-charged-symbolic`.
Phosh previously selected that bolt for Fully Charged too. A switch
from Charging to Fully Charged now removes the bolt even if the
label stays at 100%. At a lower charge limit a stop keeps the actual
battery level visible. The icon describes the reported charge state.
It cannot tell whether a cable is attached or why charging stopped.

Run `nix build .#checks.x86_64-linux.phosh-battery` to exercise the
patched callback with an offline UPower device. The check covers icon
and percentage notifications across state changes at 100% and an 80%
hold. It runs without a desktop or connection to a phone.

### Two batteries report capacity differently

On the second battery, 6,808 valid snapshots from wall charging,
follow-up and unplug showed equal nominal and remaining capacity.
Full charge stayed at 3810 mAh. In 3,995 of 3,997 snapshots with a
fresh 100% reading, remaining capacity exceeded full charge. The fresh
gauge reading and the exported percentage can change at different times.

Across the first battery's two Maximum Charge runs with snapshots and
the subsequent 75/80 run, nominal capacity exceeded remaining capacity
by 414–480 mAh in 16,359 valid snapshots. Full charge ranged from
2965–3001 mAh. In every snapshot, remaining divided by full charge,
rounded up to a whole percent, matched the fresh percentage.

These counts use individual readings, including those in interrupted
recordings. No elapsed time or current integral spans a gap. The
differences do not identify the second gauge's firmware, establish a
battery health estimate or justify applying a shared calibration.
Verify gauge identity independently on each handset before interpreting
the configuration block. An initialization retry can change RAM
settings after a successful read.

### Gauge identity and register layout

The first phone previously returned type `0x0421` and firmware `0x0110`.
The second phone's stock Android shell could not read the vendor gauge
report or boot log. A temporary Linux kernel using the
[one-time identity diagnostic](https://git.4ray.co/jean/mobile-nixos/commit/914c7b1d7c3bf235504677325c8cacee614fc4d0)
reported `unavailable`. It skipped the gauge settings pass. The installed
kernel reported the same startup error (−22) before and after the test.
These are separate observations. The second phone's model and firmware
remain unknown.

The second phone's earlier USB, wall, hold and unplug recordings give
6,820 paired voltage observations. Over the 1,800 hold readings the
median absolute difference between the gauge voltage at 0x04 and the
PMIC voltage was 5.2 mV. Interpreting 0x08 as voltage instead gave
495.8 mV. Across all pairs the difference at 0x04 stayed below 112 mV
and the difference at 0x08 exceeded 431 mV. The readings
were sequential. This supports the BQ27411 voltage layout on this phone.

The [OnePlus gauge driver][gauge-map] selects registers by device type.
Its [BQ27411 table][gauge-defs] reads the full charge estimate at 0x2c
for the vendor FCC query. Linux uses 0x0e for `charge_full`. We have
no simultaneous reading of 0x2c. Do not assume the vendor field equals
the 3810 mAh Linux reading or use either to rate battery health.

[gauge-map]: https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/oplus/kernel/charger/gauge_ic/oplus_bq27541.c#L3873-L3950
[gauge-defs]: https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/vendor/oplus/kernel/charger/gauge_ic/oplus_bq27541.h#L84-L106

### Can one rounding rule explain the discrepancy?

The [offline check][ratio] compares the fresh percentage with
100 × remaining / full, adding a constant offset between 0 inclusive
and 1 exclusive before rounding down. It caps the result at 100%.

On the second phone, the complete continuation of the wall recording
contains 3,552 fresh readings. Rounding down disagreed 192 times,
rounding to nearest 393 times and rounding up 1,177 times. No single
offset worked for every exact reading. An offset could fit the 2,586
stable readings alone, or all readings allowing ±1 mAh on each counter.
There were 88 disagreements between cached and fresh percentages.

An earlier, interrupted recording on the same boot gives a stronger
counterexample. Each window contained five identical snapshots taken
half a second apart. Both windows showed 82% and 3810 mAh full.
The cached percentage also agreed throughout both windows.

| Remaining | Battery current at center | Required offset allowing ±1 mAh on both counters |
| ---: | ---: | --- |
| 3111 mAh | +989 mA | At least 1138/3809 (about 0.299) |
| 3155 mAh | +492 mA | Below 913/3811 (about 0.240) |

These ranges do not overlap. The individual windows survived in the
raw file. The offline tool rejects the interrupted file as a complete
capture. No samples were interpolated across the interruption.

In another pair of adjacent readings just 0.500 s apart, current fell
from +991 to +89 mA while both capacity estimates rose from 3120 to
3130 mAh. At the higher measured current this interval would add only
0.14 mAh. The gauge still reported 82%. This is evidence that a change
in the counter can accompany a change in load. It does not reveal the
internal calculation. Keep the fresh percentage, current integral and
both counters separate when comparing different finish currents.

To check how common this was, take consecutive, nonoverlapping samples
400–600 ms apart within each file. Require both currents to be positive
and the absolute current change to be at least 100 mA. Compare the
direction of that change with the change in remaining capacity.

| Wall recordings | Pairs | Opposite directions | Unchanged capacity | Same direction |
| --- | ---: | ---: | ---: | ---: |
| First phone, both Maximum Charge runs and the 75/80 run | 142 | 13 | 112 | 17 |
| Second phone, Maximum Charge with the lower finish | 75 | 68 | 6 | 1 |

At cutoffs of 80 and 150 mA the second phone still showed opposite
changes in 72 of 82 and 54 of 59 pairs respectively. Adjacent pairs
can share a reading. The runs cover different loads and charge ranges.
This comparison describes those recordings only.

[ratio]: https://git.4ray.co/jean/mobile-nixos/commit/e202665147317a456613edbe2f709a32f27b3083

## Compare equivalent measurements

* Use Linux Maximum Charge (0/100) for a full-cycle comparison. Use 75/80
  separately to check automatic restart, cutoff and holding. Stock has no
  matching 80% policy here.
* In the earlier Linux traces the PMIC reported termination while charging
  remained enabled at 73% with 75/80 and 81% with 0/100. Both PMIC readings
  were 4.403 V near the 4.400 V Linux float setting. The external gauge read
  4.358 V and 4.357 V respectively. These sequential readings and different
  starting conditions cannot identify the internal trigger. Keep the Linux
  voltage and safety limits unchanged.
* Compare the stock counter with BQ27411 remaining capacity (0x0c). Linux
  `charge_now` uses nominal available capacity (0x08), `charge_full` uses
  0x0e and thresholds use gauge SOC (0x1c). After returning to Linux, nominal
  available capacity was 3466 mAh against 2964 mAh full at 100%. The last
  stock counter on USB before reboot was 2963 mAh. These were separate
  observations. Neither this ratio nor the static 4320 mAh Android power
  profile measures usable pack capacity.
* Before promoting the lower step, verify an uninterrupted 80% hold,
  natural return to 75% and resumption on one attachment. Repeat on a
  second battery. Keep the same voltage, thermal and termination protections.
  End the charging comparison at the first hardware stop, even below the
  target. Observe any subsequent gauge changes without forcing a restart
  of charging.

See [charging policy](charging-policy.md) for USB input above the target
and [Warp porting](warp-porting.md) for the limits of stock charger labels.
