#!/usr/bin/env python3
"""Check built camera systems against the accepted Crystal fingerprint system.

Usage: camera-profile.py FINGERPRINT_SYSTEM CRYSTAL_CAMERA_SYSTEM CHIMERA_CAMERA_SYSTEM
This reads store closures only; it does not access biometric state or a handset.
"""

from pathlib import Path
import sys


def contents(system, name):
    path = system / name
    assert path.is_file(), f"Missing {name} in {system.name}"
    return path.read_text()


def executable(system, name):
    path = system / "sw/bin" / name
    assert path.is_file(), f"Missing {name} in {system.name}"
    return path.resolve()


def exec_start(system, unit):
    return next(
        line for line in contents(system, f"etc/systemd/system/{unit}").splitlines()
        if line.startswith("ExecStart=")
    )


baseline, crystal, chimera = map(Path, sys.argv[1:])
for name in (
    "etc/pam.d/phosh-fingerprint",
    "etc/phosh/fingerprint.ini",
    "etc/gnome-control-center/fingerprint.ini",
    "etc/oneplus8-fingerprint/users.conf",
    "etc/oneplus8-fingerprint/touch.ini",
    "etc/fstab",
):
    assert contents(baseline, name) == contents(crystal, name), name
for unit in ("phosh.service", "fprintd.service", "qsee-supplicant.service"):
    assert exec_start(baseline, unit) == exec_start(crystal, unit), unit
assert executable(baseline, "gnome-control-center") == executable(crystal, "gnome-control-center")

for system in (crystal, chimera):
    wanted = system / "etc/systemd/user/graphical-session-pre.target.wants/xdg-user-dirs.service"
    assert wanted.is_file(), f"Media directory initialization is not enabled in {system.name}"
    assert "xdg-user-dirs-update" in wanted.read_text()
    executable(system, "xdg-user-dir")

for name in ("snapshot", "riff", "keepassxc", "firefox", "thunderbird", "nautilus"):
    assert executable(crystal, name) == executable(chimera, name), name

print(
    "PASS: camera profiles retain accepted fingerprint authentication, "
    "initialize media directories and share apps"
)
