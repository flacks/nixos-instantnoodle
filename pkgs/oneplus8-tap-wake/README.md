# Tap wake

The opt-in OnePlus 8 feature provides low-power tap wake and proximity pocket
detection. Mobile Settings → Lockscreen offers Off, Single tap and Double tap,
plus an independent Pocket detection switch. Single tap and pocket detection
are the policy defaults. Shared rollout remains disabled while the complete
mode and boot checks are qualified; enable with `mobile.oneplus8.touchWake.enable = true`.

The normal kernel build applies the gesture patch and corrects the touchscreen
DT interrupt polarity to LEVEL_LOW, matching the driver's request. Deploy this
through the normal boot-image installer. The earlier leaf-module derivation in
`default.nix` is a diagnostic for an unpatched baseline, not the deployment path:
reloading the driver under the original LEVEL_HIGH DT can prevent reattachment.

The Samsung firmware's `0x39` gesture enable and `0xe4` low-power mode follow
OnePlus's published S6SY761 driver. Firmware event ID 2 carries gesture ID 0 for
double tap and 14 for single tap. A dedicated input device reports `MSC_GESTURE`
values 1 (single) or 2 (double), without a Power key or touchscreen coordinates.
The firmware on the tested handset reports single taps reliably, but no double-tap event
was observed with the original Double tap setting. The session service therefore
uses firmware single-tap mode for either setting and recognizes a double tap as
two events 60–500 ms apart. Kernel monotonic timestamps preserve that interval
when events arrive in one batch. Screen, settings and proximity transitions
discard any pending first tap.

The device `gesture_mode` attribute takes 0 (normal touch), 1 (single tap)
or 2 (double tap). The session policy must select 0 before showing the lock screen
and on shutdown. A failed mode write attempts restoration and returns an error;
the policy must treat that as unavailable. The controller remains on the existing
power-off path during full system suspend; this feature does not enable suspend wake.

The session service preserves Power and authentication, restores normal touch
before waking the display, and releases proximity when awake. Unknown proximity
blocks tap wake; an uncovered reading must remain stable for 250 ms. Systemd
restores normal touch when the service stops and restarts it after failure.

Qualification must cover firmware events, normal touch restoration, Power wake,
pocket gating, setting changes, process failure/restart, and screen-off power.

Each input device holds a runtime-PM reference while open. The coordinate and
gesture devices share sensing ownership, so closing one cannot disable the
other. The fingerprint input rule must match the touchscreen input ancestor and
`ID_INPUT_TOUCHSCREEN=1`; matching only the I2C ancestor name also selects the
wake-gesture device and breaks scan setup.

During startup the proxy can cache an absent sensor before discovery finishes.
The daemon claims proximity when the pocket guard needs a reading, then asks
the current provider for both properties. A failed or incomplete read keeps
the guard closed until the daemon releases and retries. Each new claim starts
a fresh uncovered interval.
