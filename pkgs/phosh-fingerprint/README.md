# Optical fingerprint unlock for Phosh

This opt-in extension adds a touch-and-hold fingerprint target to Phosh's
information page. Sensor coordinates come from `/etc/phosh/fingerprint.ini`;
they are separate from the generic widget and authentication code. The target
is available only at the configured physical display size and orientation.
The OnePlus 8 module supplies its portrait geometry. The built-in monitor's
fractional scale maps that geometry to the lock screen; GTK's integer buffer
scale does not. Retry feedback is a separate, wrapping, non-interactive overlay
above the sensor so it cannot be clipped by the shrinking sensor touch target
or overlap Phosh's swipe-up hint below it.
The swipe hint reserves space for the sensor and the taller translated prompt.
The notification list scrolls above this area, including when the player or a
call is visible. The reservation stays in place during a swipe to the PIN page
and its return. Missing enrollment releases the space. Rendered widget checks
use the shell's info page with sixteen synthetic rows at 200%, 250% and 300%.

Geometry alone does not enable the target. When the lock screen becomes
eligible, it asynchronously asks fprintd for the current user's enrolled
fingers. The target stays hidden until a nonempty list is returned; missing
readers, unavailable services and errors leave PIN entry available. This query
does not claim the reader or scan a finger. Hiding or destroying the view
cancels the query, and stale replies cannot show the target. Lock/wake checks
refresh enrollment instead of relying on device-wide configuration or another
user's saved fingers. PAM still performs all authentication and account checks.

The idle target places Adwaita's symbolic fingerprint on a smaller, rimless
surface. The icon and prompt use Phosh's foreground and button colors, including
the high contrast palette. The full sensor area accepts touches. The target
retains its accessible name and tooltip. After an
unsuccessful attempt the centered prompt shows “Try again” or “Use PIN” and
stays visible when the finger lifts. With animations enabled, a short shake
moves only the icon. Phosh requests one pulse after the final unlock checks
and two for an unsuccessful helper exit. An interrupted scan or a quick tap
requests neither. The device theme honors silent mode and the user's feedback
strength. The package includes the icon theme and SVG loader explicitly.
During a scan the full optical circle is painted solid white.

The target appears after GTK completes the current layout. Showing it directly
from the lock screen's size-allocation callback can leave it mapped at 1 × 1
pixels when the compositor first supplies the full display dimensions. A
regression test exercises that initial resize and checks the target's actual
size and position. A cancellation request is immediate; the capture mask stays
until the running helper finishes cleanup.

Holding the target paints a black surround and a solid white circle, then
launches a fixed helper
from the same package. The helper runs as the desktop user and authenticates
that user's account with the dedicated `phosh-fingerprint` PAM service. Success
requires `pam_authenticate`, `pam_acct_mgmt`, unchanged PAM user identity and
`pam_end` to succeed. The helper accepts no supplied username or secret and
rejects root or elevated execution. Its PAM conversation accepts informational
messages and rejects credential prompts. The normal Phosh PIN service is
unchanged; the fingerprint account stack includes its account policy.

Releasing the target, blanking, leaving the information page, resizing to an
unsupported geometry, submitting a PIN or destroying the screen cancels the
request. The UI sends SIGINT to the helper; pam_fprintd consumes it through
signalfd and synchronously releases the device after hardware cleanup. The
helper blocks SIGINT before bus access so an early cancellation is queued.
The mask stays visible until the helper exits. The read-only `scan-active`
property covers this same interval, including cancellation cleanup. Phosh uses
that state to move its separate top status bar below the lock-screen mask, using
the existing modal-layer ordering, and restores the bar when cleanup finishes.
Lock-screen destruction also clears the shell state. The process deadline remains a
last resort for an unresponsive service, without guaranteeing clean teardown
after a service failure. The UI always reaps the helper and rejects late
results from cancelled or destroyed views. It checks visibility and blanking
again at Phosh's actual unlock signal. Nothing calls logind's unconditional
session-unlock API.

## Attempt limit

Mobile Settings → Lock Screen → Fingerprint unlock defaults to **10** scans.
Set an attempt limit from 1 to 9,999 or select **Unlimited attempts**. Switching
Unlimited off restores the saved number. The settings are stored in the
`mobi.phosh.fingerprint` schema as `max-attempts` and `unlimited-attempts`.

Phosh reads both settings when it creates the lock screen. Changing the
preference, waking the screen or returning from the PIN page leaves the
current allowance unchanged. A scan counts once the authentication helper
starts, even if interrupted. Releasing before it starts consumes no attempt.
When the limit is reached, Phosh prompts for the PIN. PIN entry stays available
throughout. If the schema or either key is missing, Mobile Settings hides
the group and the lock screen falls back to PIN entry.

The schema is installed with Phosh's other schemas before Meson builds the
installed cache. The install check reads both defaults from the packaged
cache in isolation.

Unlimited removes the lock screen count limit only. The half-second cooldown,
one match attempt per PAM request, five-second PAM timeout and ten-second
helper deadline still apply. Poor capture quality can cause fprintd to request
another capture within a single PAM request.

## Verification

Focused tests compile the actual helper and widget. They cover denied or
expired accounts, required password changes, a changed PAM user, failed PAM
cleanup, target geometry, successful and rejected helper exits, cooldown,
attempt limits, quick repositioning, visible retry feedback, icon loading,
opaque mask rendering before capture, actual X11 window pixels above a real
HdyCarousel, queued cancellation, delayed hardware
cleanup, cancellation before and after process start, and destruction
before completion. Native builds use these focused checks rather than claiming
the full upstream Phosh test suite. A private D-Bus fixture also covers empty
enrollment, reader and enrollment errors, current-user lookup, refreshed
enrollment and delayed replies after cancellation or destruction. Physical
checks on unit B established
correct placement, real PAM unlock, wrong-finger rejection and PIN fallback;
the focused tests alone are not that hardware evidence.

Native GNOME enrollment, explicit per-finger deletion, the revised idle target,
and mandatory Keymaster token verification are accepted on unit B. Backend
verification is documented in `../libfprint-goodixtee/README.md`.

Software screenshots and direct framebuffer samples showed black surrounding
pixels but did not establish emitted panel light. A display-only check then
confirmed that three HBM pulses brighten only the white optical circle. Short
mask transitions with and without HBM also produced no whole-screen flash.
During a full-redraw unlock comparison, the owner identified the remaining
visible content as the separate top status bar. The stacking correction moves
that surface below the lock-screen mask during capture and hardware cleanup.

On September 25, 2026, the owner accepted normal fingerprint unlocking after
this correction: only the circle brightens and everything returns normally.
The temporary full-redraw setting is off. This qualifies the lock-screen
transition on unit B, without claiming atomic display/HBM synchronization or
physical fingerprint qualification on unit A's damaged display.
