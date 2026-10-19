# OnePlus 8 fingerprint illumination

This diagnostic extends the already enabled Samsung AMB655UV01 panel driver.
It is enabled only in Chimera's fingerprint development kernel. It adds
`/sys/kernel/debug/ae94000.dsi.0/fingerprint_hbm` on `oneplus,instantnoodle`.
This debugfs control is temporary and is not a stable API for fprintd.

A root process with `CAP_SYS_ADMIN` writes `1` to request two seconds of
illumination on an already lit panel, or `0` to release it early. Reading the
file reports whether illumination still owns brightness. A second request
returns `EBUSY` while illumination is active; it cannot renew the timeout.
Blanking and panel reset also end illumination. No automatic request occurs
at boot, probe, resume or module loading.

The installed Android B DTB and bootloader selection identify the 19101
AMB655UV01 panel on Chimera. Its fingerprint sequence is control `53 e0`,
brightness `51 0f 60`, then a 34 ms settling interval. Release restores the
latest ordinary brightness request before control `53 20` and a 16 ms wait.
Other products using the AMB655UV01 name have different command tables.
The firmware attribution is recorded in the fingerprint notebook and
`oneplus8-fingerprint-stock-panel.json` in the shared artifacts directory.

All panel commands, brightness changes and work callbacks share the existing
DSI mutex. During illumination ordinary positive brightness changes are
cached; the normal backlight API continues to report that cached value.
An old timeout callback cannot cut short a newer request. A failed release
keeps ownership visible and blocks another request. An explicit `0` or
blanking retries restoration; panel unprepare clears it by resetting the
panel. Debugfs removal drains callbacks before the timeout is cancelled and
DSI is detached.

The timeout is best effort if DSI transfers or kernel scheduling fail. A
failed hardware transfer cannot guarantee restoration; errors remain visible
in the kernel log. The display must show a black surface with only the sensor
area illuminated before requesting HBM. This kernel control does not draw
that surface or claim that the sensor captured a useful fingerprint.

`test.py` applies the exact patch without fuzz to the packaged base panel
patch, then executes its actual C functions using DSI, clock and workqueue
doubles. It covers command order, denied and repeated requests, brightness
updates, blanking, stale callbacks, transfer errors, failed cleanup, panel
reset and callback removal. Native Kbuild still checks integration with the
real kernel. Enrollment and useful image quality remain to be verified.

Formatting uses the pinned kernel clang-format configuration with its column
limit adjusted to 100, matching checkpatch's current limit. The complete
patch must also pass `checkpatch.pl --patch --strict --no-signoff` with the
patch fed on standard input (tracked filenames trigger source-file mode).
DCO submission is a separate review step.

`packages.aarch64-linux.oneplus8-fingerprint-preview` supplies the black
layer-shell surface and white sensor circle. Run it as the desktop user in
that user's Wayland session. It refuses multiple monitors, landscape or a
non-native pixel mapping, reports readiness after drawing, and exits after
five minutes or SIGTERM. It has no privileged sensor or HBM operations.
A compositor round trip and settling delay are preparation evidence, not
proof of physical illumination; observe the first hardware test.

The current preview uses a 127-pixel radius to match the installed G5 mask.
The packet's `84.0` field is the sensor angle in degrees, not the radius.
The initial hardware tests below used the earlier 84-pixel preview radius.

On September 24, 2026, Chimera completed one illuminated internal frame read
on the retained generation 43 kernel. All seven G5 commands and cleanup
returned zero. Illumination remained active throughout the 805 ms client
service, then explicit release restored ordinary brightness. The user
confirmed brief brightening with a finger on the circle and normal Phosh
restoration after the preview closed. No image was exported or scored.

A separate automatic timeout check observed illumination active at 2,019 ms
and inactive at 2,121 ms after enable returned. Requested and reported
brightness were both 561 before and after. The preview stopped, the power
module remained unloaded, and the TEE frontend reported no recovery need.
This validates normal timeout behavior; transfer and scheduling failures
retain the limitations described above.

Evidence is in the flat project artifacts directory under
`oneplus8-fingerprint-illumination-`: `capture.json`, `timeout.json`,
`build.json`, `image-audit.json`, `boot.json`, and `postboot.json`.
The diagnostic generation is retained for subsequent userspace development.
