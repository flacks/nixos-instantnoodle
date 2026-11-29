#!/usr/bin/env python3
"""Compare built camera and fingerprint closures from two handsets."""

import argparse
from pathlib import Path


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


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("baseline", type=Path, help="Accepted fingerprint system closure")
parser.add_argument("matching", type=Path, help="Camera system closure for the same handset")
parser.add_argument("second", type=Path, help="Camera system closure for the other handset")
args = parser.parse_args()
baseline, matching, second = args.baseline, args.matching, args.second
for name in (
    "etc/pam.d/phosh-fingerprint",
    "etc/phosh/fingerprint.ini",
    "etc/gnome-control-center/fingerprint.ini",
    "etc/oneplus8-fingerprint/users.conf",
    "etc/oneplus8-fingerprint/touch.ini",
    "etc/fstab",
):
    assert contents(baseline, name) == contents(matching, name), name
for unit in ("phosh.service", "fprintd.service", "qsee-supplicant.service"):
    assert exec_start(baseline, unit) == exec_start(matching, unit), unit
assert executable(baseline, "gnome-control-center") == executable(matching, "gnome-control-center")

for system in (matching, second):
    wanted = system / "etc/systemd/user/graphical-session-pre.target.wants/xdg-user-dirs.service"
    assert wanted.is_file(), f"Media directory initialization is not enabled in {system.name}"
    assert "xdg-user-dirs-update" in wanted.read_text()
    executable(system, "xdg-user-dir")

for name in ("snapshot", "riff", "keepassxc", "firefox", "thunderbird", "nautilus"):
    assert executable(matching, name) == executable(second, name), name

print(
    "PASS: camera profiles retain accepted fingerprint authentication, "
    "initialize media directories and share apps"
)
