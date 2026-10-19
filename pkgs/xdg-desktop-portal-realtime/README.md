Backports upstream PR 1713 (50985ada2c1c9327ad59992cc0fa4ea7f9396d2c
and d7f8e732c4dbf3d3444f450979c00f5aaf59f02c) to the pinned 1.20.x portal.
The fix keeps the PID namespace and RTKit ownership checks intact and obtains
the namespace descriptor with PIDFD_GET_PID_NAMESPACE. It requires Linux 6.11
or newer; this override is only used by the OnePlus 8 profile (Linux 7.1).
Version 1.22 and later use their upstream implementation.

Run `python3 test-realtime.py` from the signed-in desktop session. From SSH,
use `systemd-run --user --wait --pipe --collect python3 /path/to/test-realtime.py`
so RTKit's active-user authorization applies. This NixOS integration probe uses
the installed systemd library to make its own D-Bus request; spawning busctl
would ask to promote a different application's process and must be rejected.
It asks the actual portal to promote only its own thread to priority 1, verifies
SCHED_RR with reset-on-fork, then restores the old non-RT scheduling policy
(retaining reset-on-fork until exit, as required for unprivileged callers).
It neither starts an audio stream nor changes an existing audio process.
The unpatched portal fails with the reproduced `fstatat ns/pid` error.

The package retains all upstream Nix build checks. After deployment, also
verify that restarting WirePlumber while the portal is already running gives
its data loop SCHED_RR automatically. Do that only while no call is active.
Bluetooth listening and range remain separate physical acceptance checks.
