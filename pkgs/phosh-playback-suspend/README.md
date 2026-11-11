# Shared Phosh playback suspend protection

This package patches Phosh's existing audio/session/suspend managers. Eligible
uncorked host client streams inhibit GNOME suspend only; the display can still dim,
lock and turn off. Paused streams can remain open without blocking suspend. Event
and virtual infrastructure streams do not count as media playback. Muting audio or
setting its volume to zero does not imply pause.

GVC exports `is-corked` on client streams and `playback-active` / `playback-ready`
on its shared mixer control. Readiness requires a successful current-context full
snapshot and event subscription. Initial connection, failed queries and reconnects
remain unknown and request protection until authoritative state returns.

Phosh's suspend manager owns separate playback/hotspot tokens. Asynchronous GNOME
requests target the selected unique owner; old tokens are never sent to its
replacement. Pending requests finish on shutdown so returned cookies can be
released. Release failure retains ownership for retry or confirmed owner removal.
A pause followed quickly by playback acquires fresh protection independently of an
uncertain earlier release. No session cookie is treated as a file descriptor.

`system/mobile/phosh-resume.nix` applies these patches after GVC materialization and
the existing reconnect patch, and runs the focused checks during native
Phosh compilation. `test-gvc.py` extracts actual GVC callbacks and stubs only audio /
object boundaries. `test-session.py` and `test-suspend.py` compile actual new code
against GLib/GIO and drive a private D-Bus, including replacement, cancellation,
failed acquire/release, late replies and shutdown. They require a native C compiler,
GIO development files, pkg-config, Python and dbus-daemon. Host builds can supply
`GIO_TEST_CFLAGS` and `GIO_TEST_LIBS`; ARM checks run on the native ARM builder.
`test-init.py` also compiles the real initialization callback against the actual
audio-manager declarations, checking the integration API before a full build.

For an already materialized/patched Phosh source directory:

```sh
python3 -B test-gvc.py /path/to/phosh-source
python3 -B test-session.py /path/to/phosh-source
python3 -B test-suspend.py /path/to/phosh-source
python3 -B test-init.py /path/to/phosh-source
```

This does not enable automatic suspend. Active/held calls, microphone-only capture,
paused Waydroid behavior and daily-use recovery require their own qualification.
An application continuously producing uncorked silence can keep the phone awake;
no audio samples, MPRIS metadata or application-name allowlists are used to guess
whether it should be considered paused. A failed inhibitor request is logged as
unresolved, never reported as acquired protection.
