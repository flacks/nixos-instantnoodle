# AW8697 on OnePlus 8

This external input driver exposes `FF_RUMBLE` to feedbackd. The runtime package
contains only the driver and its udev rule. The optional development package also
contains a manually loaded wiring fixture and a bounded pulse tool.

The OnePlus 8 integration uses I2C11 at address `0x5a`, reset GPIO 72 active low,
and the stock actuator's nominal 170 Hz frequency. Both drive ceilings use the
stock OnePlus 8 value of 54. Mobile Settings → Feedback → Haptic strength limits
effects within this ceiling. The shared default is 60%, selected by the owner on Crystal after confirming
that Mobile Settings adjusts strength correctly. This is an
unlocked user preference; 100% permits the stock ceiling. Pulse timing comes from
the device feedback theme. Per-device resonance calibration and sustained
full-strength use remain unqualified; no calibration or boost changes are made.
The device tree supplies the ceiling without a runtime driver override.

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
Hardware acceptance is tracked separately in the OnePlus 8 XWiki pages.
