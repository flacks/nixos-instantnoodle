# AW8697 on OnePlus 8

This external input driver exposes `FF_RUMBLE` to feedbackd. The runtime package
contains only the driver and its udev rule. The optional development package also
contains a manually loaded wiring fixture and a bounded pulse tool.

The OnePlus 8 integration uses I2C11 at address `0x5a`, reset GPIO 72 active low,
and a nominal frequency of 170 Hz. The device tree limits drive and overdrive
to 54, following the older OnePlus LRA_0619 continuous mode profile. There is
no runtime driver override. The OxygenOS 13.1 driver also supports prerecorded
waveforms. Its duration settings do not directly specify Linux drive levels.

Mobile Settings → Feedback → Haptic strength caps the theme's pulse magnitude.
The shared default of 60% can be changed per user. Upstream feedbackd 0.8.11
also sets the input device's master gain to `0xc000`. For a single full-scale
rumble pulse, the input subsystem scales the request before the driver rounds
up to the next register step.

| Slider | Requested magnitude | After master gain | Drive and overdrive |
| --- | ---: | ---: | ---: |
| 60% | 39321 | 29491 | 25 |
| 100% | 65535 | 49152 | 41 |

These are calculated values. Actual motor acceleration, individual resonance
and sustained full-strength operation remain unqualified. Avoid reading the
vendor `f0` and `cali` attributes as passive telemetry. Their read handlers
can start a measurement and change motor registers.

`dtb.py` transforms only the selected kernel's device tree. It first verifies the
stock-proven GPIO 61 conflict, removes that pin from the panel AVDD regulator,
and enables I2C11 with a haptics child. The slider bus remains unchanged. Every
resulting property is compared against the permitted changes. It preserves the
kernel identity, allowing the external module to use the exact booted kernel.

The properties `awinic,resonance-frequency-hz`, `awinic,drive-level` and
`awinic,overdrive-level` are provisional. An upstream submission needs a reviewed
binding and board DTS change; this is not an accepted upstream binding. There is
no RAM waveform firmware, interrupt handling, or factory calibration support.

Core register fault tests run during native builds. `test_dtb.py` exercises the
DT transformation using the diagnostic fixture; the Nix DT derivation runs it.

## Experimental alert strength

With OnePlus 8 haptics already enabled, set
`mobile.oneplus8.haptics.strongerAlerts = true;` to try a different feedbackd
gain curve. The option defaults to false. It applies only to the built-in
AW8697 and only to 150–250 ms pattern pulses for incoming calls, generic
notifications, instant messages, SMS and email. Key presses, fingerprint
feedback and slider levels through 60% keep the usual gain.

For a full-magnitude theme pulse, the calculated register values follow.

| Slider | Standard | With stronger alerts |
| --- | ---: | ---: |
| 60% | 25 | 25 |
| 70% | 29 | 32 |
| 80% | 33 | 40 |
| 90% | 37 | 47 |
| 100% | 41 | 54 |

The service applies the theme and user caps first. Above 60% it scales one
rumble effect per pulse and requests full input gain for that effect. If
the gain request fails, the scaled effect plays at ordinary gain and can
feel weaker. The kernel, device tree, timing and calibration stay the same.

Input gain is shared. Other clients using the motor during an alert also
see that gain. The service restores the normal gain on cleanup. A hard
crash or failed write can leave it raised until feedbackd reinitializes
the device. Qualify short alerts on the handset before enabling this
option for routine use. Register values alone cannot predict how strong
a vibration will feel.

`nix build .#checks.x86_64-linux.haptic-alerts` checks the module selection,
the strength curve and driver register scaling. The optional package build
also exercises the daemon's device handling with simulated input events.
