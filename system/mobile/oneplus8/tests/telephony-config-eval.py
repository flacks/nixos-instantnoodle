#!/usr/bin/env python3
"""Check phone messaging/dialer integration and user-owned carrier settings."""

import json
from pathlib import Path
import subprocess


repo = Path(__file__).resolve().parents[4]
expression = """c: {
  enabled = c.mobile.oneplus8.telephony.enable;
  calls = c.programs.calls.enable;
  packages = map (p: p.pname or "") c.environment.systemPackages;
  dbus = map (p: p.pname or "") c.services.dbus.packages;
  daemonTargets = c.systemd.user.services."sm.puri.Chatty-daemon".wantedBy;
  smsHandler = c.xdg.mime.defaultApplications."x-scheme-handler/sms";
  insecureExceptions = c.nixpkgs.config.permittedInsecurePackages or [];
  profiles = c.networking.networkmanager.ensureProfiles.profiles;
  networkManagerPatches = map toString c.networking.networkmanager.package.patches;
  modemRequires = c.systemd.services.ModemManager.requires;
  modemPatches = map toString c.networking.modemmanager.package.patches;
  modemRestartIfChanged = c.systemd.services.ModemManager.restartIfChanged;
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
    assert config["enabled"] and config["calls"], host
    assert "calls" in config["packages"] and "chatty" in config["packages"], host
    assert "spacebar" not in config["packages"], host
    assert "callaudiod" in config["dbus"] and "chatty" in config["dbus"], host
    assert "gnome-session.target" in config["daemonTargets"], host
    assert config["smsHandler"] == "sm.puri.Chatty.desktop", host
    assert config["insecureExceptions"] == ["olm-3.2.16"], host
    assert all(
        profile.get("connection", {}).get("type") != "gsm"
        for profile in config["profiles"].values()
    ), f"{host}: carrier/APN selection must remain owned by NetworkManager Settings"
    assert any(
        patch.endswith("networkmanager-qcom-selected-initial-eps.patch")
        for patch in config["networkManagerPatches"]
    ), f"{host}: selected APN must configure embedded Qualcomm initial attach"
    dependencies = config["modemRequires"]
    assert "embedded-sdx55-online.service" in dependencies, host
    assert "polkit.service" not in dependencies, (
        f"{host}: unrelated policy updates must not stop calls and data"
    )
    assert any(
        patch.endswith("modemmanager-polkit-lifetime.patch")
        for patch in config["modemPatches"]
    ), f"{host}: change the packaged dependency; a drop-in cannot remove Requires"
    assert config["modemRestartIfChanged"], (
        f"{host}: actual modem service updates must still take effect"
    )

print("PASS: shared Calls/Chatty, session activation and user-owned carrier settings")
