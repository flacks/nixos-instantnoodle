# Author: Jean Lucas <jean@4ray.co>
{
  lib,
  systemd,
  python3,
}:
assert lib.assertMsg (
  lib.versionAtLeast systemd.version "261" && lib.versionOlder systemd.version "262"
) "The wake-timer backport is scoped to systemd 261; reassess it when upgrading systemd.";
systemd.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./retain-wake-deadline.patch ];
  postPatch = (old.postPatch or "") + ''
    ${python3}/bin/python3 ${./test_timer_clock.py} src/core/timer.c --cc "$CC"
  '';
  passthru = (old.passthru or { }) // {
    instantnoodleWakeTimerFix = "5f2d15abf492f08feb7e72d5594503966d8481e5";
  };
})
