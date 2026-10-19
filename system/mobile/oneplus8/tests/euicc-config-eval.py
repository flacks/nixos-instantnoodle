#!/usr/bin/env python3
"""Verify the QRTR LPA is packaged only for the Chimera development phone."""

import json
from pathlib import Path
import subprocess


repo = Path(__file__).resolve().parents[4]
expression = """c:
  let lpas = builtins.filter (p: (p.pname or "") == "lpac") c.environment.systemPackages;
  in {
    enabled = c.mobile.oneplus8.euicc.enable;
    count = builtins.length lpas;
    flags = if lpas == [] then [] else (builtins.head lpas).cmakeFlags;
  }"""

for host in ("chimera", "crystal"):
    result = subprocess.check_output(
        [
            "nix",
            "eval",
            "--json",
            f".#nixosConfigurations.{host}.config",
            "--no-update-lock-file",
            "--apply",
            expression,
        ],
        cwd=repo,
        text=True,
    )
    config = json.loads(result)
    expected = host == "chimera"
    assert config["enabled"] == expected, host
    assert config["count"] == int(expected), host
    assert ("-DLPAC_WITH_APDU_QMI_QRTR:BOOL=TRUE" in config["flags"]) == expected, host

print("PASS: QRTR LPA staged only on Chimera")
