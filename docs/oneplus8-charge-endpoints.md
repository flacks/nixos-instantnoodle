# OnePlus 8 charge reporting and early termination

On one project 19821 handset, OxygenOS 13 continued charging past the
point where Linux had stopped on two earlier cycles. The stock percentage,
Android's Full status and the end of measured battery current occurred at
different times. Keep those events separate when diagnosing an early stop.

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
* For the next Maximum Charge comparison, vary only the optional 500 mA
  step at 4.340 V. Match initial voltage, temperature, source and load as
  closely as possible. Check for continued net charge near 4.359 V and
  record the first hardware stop, even if the percentage differs. Preserve
  the existing voltage, thermal and termination protections.

See [charging policy](charging-policy.md) for USB input above the target
and [Warp porting](warp-porting.md) for the limits of stock charger labels.
