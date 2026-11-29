# Phosh playback suspend implementation notes

The original implementation split suspend protection across three components.
The [design](../specs/2026-11-11-phosh-playback-suspend-design.md) describes
the ownership model. See [automatic suspend](../../automatic-suspend.md) for
the configuration and measured hardware behavior.

1. GVC publishes corked state and distinguishes an active stream from a
   complete, authoritative stream snapshot. Event and virtual streams are
   excluded. Muted or zero-volume playback still counts. Per-index replies,
   a failed enumeration and callbacks from an obsolete connection cannot
   establish readiness.
2. The session manager binds each inhibit cookie to the unique D-Bus service
   owner and the caller that acquired it. A timed-out acquire or release
   retires a private caller so GNOME can clean up through sender disappearance.
   An old cookie must never reach a replacement service.
3. The suspend manager keeps audio playback and hotspot inhibition independent.
   It conservatively holds the audio lease while reconnecting until GVC has a
   complete snapshot. Disposal releases owned state.

[The package](../../../pkgs/phosh-playback-suspend/README.md) contains the
patches and regression fixtures. Tests exercise actual upstream callbacks,
a private D-Bus session, reconnect transitions, acquisition failures and
cleanup. The Phosh package also runs them during its native build.
