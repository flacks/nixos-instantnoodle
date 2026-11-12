#!/usr/bin/env python3
"""Load two actual rendered generation units in a non-running systemd manager."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


template = Path(sys.argv[1]).read_text()
true = shutil.which("true")
assert true
# Only executable paths are substituted: verify must not build or execute the
# ARM programs. In particular, retain Type, BusName, dependencies and hardening.
unit = re.sub(r"^(Exec[A-Za-z]+)=(.+)$", lambda m: m[1] + "=" + true,
              template, flags=re.MULTILINE)
stub = "[Unit]\nDefaultDependencies=no\n[Service]\nType=oneshot\nExecStart=" + true + "\n"

with tempfile.TemporaryDirectory(prefix="modem-unit-loading-") as temporary:
    root = Path(temporary)
    source = root / "ModemManager@.service"
    source.write_text(unit)
    units = []
    for generation in (1, 2):
        path = root / f"ModemManager@g{generation}-{'a' * 32}.service"
        path.symlink_to(source.name)
        units.append(str(path))
    for name in ("sysinit.target", "basic.target", "shutdown.target", "sockets.target"):
        (root / name).write_text("[Unit]\nDefaultDependencies=no\n")
    for name in ("polkit.service", "dbus.service", "embedded-sdx55-online@.service"):
        (root / name).write_text(stub)
    (root / "dbus.socket").write_text(
        "[Unit]\nDefaultDependencies=no\n[Socket]\nListenStream=/run/dbus/system_bus_socket\n")
    runtime = root / "runtime"
    runtime.mkdir(mode=0o700)
    # The user test manager uses the same unit/bus-name loader while keeping
    # all manager scratch state inside the unprivileged Nix build directory.
    result = subprocess.run(
        ["systemd-analyze", "--user", "--man=no", "--generators=no", "--recursive-errors=no",
         "verify", *units], text=True, capture_output=True, timeout=30,
        env=os.environ | {"SYSTEMD_UNIT_PATH": str(root), "XDG_RUNTIME_DIR": str(runtime)},
    )
    assert result.returncode == 0, result.stdout + result.stderr

print("PASS: two generation-specific ModemManager units load together")
