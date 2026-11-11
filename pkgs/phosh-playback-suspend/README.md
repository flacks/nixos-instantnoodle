# Shared Phosh audio suspend protection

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
replacement. Each lease has its own private D-Bus caller connection: GNOME removes its
inhibitors when that caller disappears. A missing acquisition or release reply
therefore retires the private caller before local cleanup completes. The shared
session connection stays open. Setup and method calls have bounded timeouts; a
failed local close retains ownership for retry. This avoids losing an unknown
cookie or retrying a release that the server already completed.
A pause followed quickly by playback acquires fresh protection independently of an
uncertain earlier release. No session cookie is treated as a file descriptor.

`system/mobile/phosh-resume.nix` applies these patches after GVC materialization and
the existing reconnect patch, and runs the focused checks during native
Phosh compilation. `test-gvc.py` extracts actual GVC callbacks and stubs only audio /
object boundaries. `test-session.py` and `test-suspend.py` compile actual new code
against GLib/GIO and drive a private D-Bus, including replacement, cancellation,
failed acquisition, pending release, late replies and shutdown.
`test-uncertain.py` independently delays both state-changing replies past the
production timeout and verifies backend/local cleanup while the shared client
connection remains open. Its service models GNOME's caller-disappearance cleanup. They require a native C compiler,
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
python3 -B test-uncertain.py /path/to/phosh-source
```

This does not enable automatic suspend. Active/held calls, microphone-only capture,
paused Waydroid behavior and daily-use recovery require their own qualification.
An application continuously producing uncorked silence can keep the phone awake;
no audio samples, MPRIS metadata or application-name allowlists are used to guess
whether it should be considered paused. A failed inhibitor request is logged as
unresolved, never reported as acquired protection.

Capture is observed independently through GVC source outputs. `capture-active`
and `capture-ready` cover real-client, non-event, uncorked capture, including
muted/zero-gain and output-monitor recording. Incomplete snapshots, pending
queries and reconnects retain protection. Query operations are owned/cancelled
by the mixer without retaining it; revision tombstones reject removed/replaced
stream rows and are retired when no query can still deliver them.

`capture.patch` is applied after the existing three patches. `test-capture.py`
executes the actual callbacks with real GLib/libpulse headers and sanitizers.
The capture lease uses the same checked ownership machinery as playback but
remains a distinct reason. This source implementation does not qualify physical
recording, reconnect recovery or enable automatic suspend on either phone.
