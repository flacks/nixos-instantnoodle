# Optical fingerprint enrollment in GNOME Settings

This patch adds a sensor-aligned target to the existing Users fingerprint dialog.
GNOME Settings still owns finger selection, enrollment progress, retries and
cancellation through fprintd. The helper never handles fingerprint images or
templates. Unconfigured readers keep the upstream behavior.

The optional `/etc/gnome-control-center/fingerprint.ini` names the fprintd device
and supplies its display width, height, sensor center and radius in physical
pixels. The OnePlus 8 module shares this geometry with the Phosh lock screen.
Enrollment requires a single display in the configured portrait geometry and a
compositor supporting GTK4 Layer Shell. Physical coordinates use the monitor's
fractional scale rather than GTK's integer buffer scale. Changing scale during
enrollment cancels safely; reopening uses the new layout. Headless Phoc checks
cover 200%, 250% and 300%, including target pixels and real scale changes.

Before enrollment starts, Settings requests the existing PolicyKit enrollment
authorization for the same system-bus connection used by fprintd. It then waits
for the Settings window to regain focus and for the target to map and draw.
The transparent target consumes touches only over the sensor circle. Native
GNOME Settings retains its own progress, instructions, completion and Cancel
controls. Closing the dialog, switching apps, blanking the screen, changing
display geometry or reaching the five-minute limit cancels enrollment. The
circle remains until the uncancelled EnrollStop reply drains the hardware
helper; normal completion removes it after backend cleanup. There is no
replacement enrollment window or second progress bar.

Pressing the target animates a brief glow around it. The sensor's central white
area stays at its intended intensity throughout; the decorative animation does
not vary the image illumination. The backend separately waits for touchscreen
placement and requires a new contact before another scan.

`test.nix` compiles the actual helper with warnings as errors and runs it in a
headless Phoc session. A private PolicyKit fixture checks the authorization
subject and action. Tests exercise readiness, denial, cancellation with a late
authorization reply, focus loss, changing focus during authorization, and screen
blanking, transparent rendering and delayed cancellation cleanup. The callback fixture compiles the patched dialog code and checks
that the stop acknowledgement owns removal. They do not exercise the fingerprint hardware or replace a physical
enrollment check in the target user's session.

The companion management patch provides explicit per-finger deletion. Secure
template deletion and mandatory Keymaster authentication are implemented by
the backend, documented in `../libfprint-goodixtee/README.md`. Keep existing
enrollments when testing this interface.

On September 25, 2026, the test handset completed right-thumb enrollment through this
native dialog, preserving its existing left thumb. The target appeared and
captured on placement. Eighteen accepted samples and two duplicate-placement
retries ended in a successful save and clean shutdown. Both thumb labels are
listed by fprintd. The same Settings process recovered from an earlier operation
error without being closed; that earlier error's exact cause was not captured.
The owner then confirmed that the new right thumb unlocks the test handset and an
unenrolled finger is rejected. Existing left-thumb unlock was also confirmed.
Enrollment and the subsequently refined lock-screen target are accepted.

Panel HBM is global. The optional `Illumination` configuration supplies a
read-only `BrightnessFile` and equally sized `BrightnessLevels` and `DimAlphas`
integer lists. Levels are strictly increasing raw panel values; alpha is 0–255.
The overlay interpolates and clamps these values, adding a translucent black
surround beneath the unchanged white sensor circle. Missing configuration keeps
the transparent behavior; invalid configuration prevents enrollment preparation.
The OnePlus 8 module uses the installed 19101 panel's stock table, without
rescaling raw DCS brightness by the backlight's maximum value.

The surround is dimmed once, when the enrollment target appears, and stays at
that level between captures. Pressing and lifting only animate the small target
glow; they do not change the surrounding dialog's brightness. The initial raw
brightness selects the compensation level for this enrollment session. Native
progress, instructions and Cancel remain visible and interactive. Cancellation
retains the overlay until the existing EnrollStop acknowledgement, then removes
it; completion and failure use the same cleanup boundary.

The test handset's display-only comparison reproduced two flashes with contact-lifetime
dimming and one flash with steady dimming, while the text stayed readable.
The helper sends one HBM pulse for an ordinary scan. Holding compensation steady
removes the extra software dim/undim transition without adding scan delays or
pretending that userspace and panel commands are atomic. The test handset subsequently
passed native enrollment with one flash per capture, readable progress and
working Cancel with normal brightness restoration. A completed enrollment
produced a usable right-index fingerprint; unlocking with it also restored
normal brightness.

Rendering checks cover steady compensation before, during and after contacts,
unchanged white sensor pixels, retained cancellation masking, interpolation,
invalid tables and brightness-read failure during preparation. Unconfigured
readers retain transparent behavior. Lock-screen circle-only lighting and
normal restoration were physically accepted on the test handset with normal rendering
on September 25, 2026.

Reference: [OnePlus optical fingerprint dimming](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8250/blob/01fb3921e0f57c338c95f9bcbe1a9938821c7e6d/kernel/msm-4.19/techpack/display/oplus/oplus_onscreenfingerprint.c).

The dialog observes both screen blanking and logind's `LockedHint` for the user's
graphical display session, including when only the saved-finger list is open.
Phosh's `org.gnome.ScreenSaver` state follows display power: waking the display
does not mean authentication succeeded. Settings therefore waits until the
display is awake and the session is actually unlocked. Locking cancels any
active enrollment, waits for its cleanup and releases fprintd's exclusive claim.
After unlocking, the same modal reclaims the reader; a bounded retry handles the
lock screen still completing its own Release. Pending Claim and Release calls
are drained even if the modal closes. The session callback tests cover idle and
active enrollment, quick lock/unlock, late replies and reader contention.

The test handset physically passed the modal handoff check on September 25, 2026: an
enrolled thumb unlocks while Fingerprint Login remains open, and the same modal
is usable afterward. Status traces show successful matching before logind
reports unlocking, with illumination and sensor ownership released afterward.
All five saved fingers were preserved.

The installed trusted app has reported its configured capacity after five
saved fingers. Tests must preserve existing enrollments unless the owner
explicitly chooses a spare to replace. The final native check retained both
thumbs and the left index, re-enrolled the chosen right index and kept those
four entries at the owner's request. Its status trace confirms completion, a
subsequent match and clean hardware release; no biometric payload was recorded.

A small noninteractive cue above the sensor mirrors GNOME's current instruction
and accepted-scan feedback. It is drawn above the steady compensation layer,
so low display brightness cannot hide that cue. The native dialog retains its
progress, Cancel and completion controls. With the confirming Goodix backend,
the final two stages ask for fresh placements of the same finger; only the
backend can declare completion. No new panel commands or dim/undim transitions
are introduced. Rendering tests check readable feedback over an opaque mask
while preserving the white sensor area and black surround. This refinement
still needs physical acceptance.

The confirmation instruction counts backward from fprintd’s total stages.
fprintd adds a duplicate-check stage to the driver’s 34 stages (35 on the live
device); this must not hide the instruction or advance it a capture early.

## Sound device removal

Settings observes device-list changes without saving their automatic fallback
selection as a new preferred output or microphone. This lets WirePlumber restore
a previously selected headset after reconnection, while an explicit selection in
Sound still changes the preference. The regression fixture compiles the actual
`CcDeviceComboRow`, Blueprint template and GTK model with only the GVC audio I/O
boundary controlled. It checks selected and earlier-row removal, an empty list,
returning devices, server updates and deliberate selections for input and output.
It does not replace physical Bluetooth suspend/resume qualification.
