#!/usr/bin/env python3
"""Evaluate GNSS opt-in through both real phone configurations; build no kernel."""
import configparser
import json
from pathlib import Path
import subprocess

repo = Path(__file__).resolve().parents[4]
expression = r'''system: let
  inspect = c: {
    enabled = c.mobile.oneplus8.gnss.enable;
    geoclue = c.services.geoclue2.enable;
    mm = c.networking.modemmanager.package.outPath;
    patches = map builtins.baseNameOf c.networking.modemmanager.package.patches;
    killMode = c.systemd.services.ModemManager.serviceConfig.KillMode;
    stateDirectory = c.systemd.services.ModemManager.serviceConfig.StateDirectory or null;
    stopPost = c.systemd.services.ModemManager.serviceConfig.ExecStopPost or [];
    stopTimeout = c.systemd.services.ModemManager.serviceConfig.TimeoutStopSec or null;
    coreLimit = c.systemd.services.ModemManager.serviceConfig.LimitCORE or null;
    stateDirectoryMode = c.systemd.services.ModemManager.serviceConfig.StateDirectoryMode or null;
    config = if c.services.geoclue2.enable then c.environment.etc."geoclue/geoclue.conf".text else null;
    demo = c.services.geoclue2.enableDemoAgent;
    package = c.services.geoclue2.package.outPath;
    dbusPackages = map (p: p.outPath) c.services.dbus.packages;
    systemdPackages = map (p: p.outPath) c.systemd.packages;
    service = if c.services.geoclue2.enable then c.systemd.services.geoclue.serviceConfig else {};
    user = if c.services.geoclue2.enable then c.users.users.geoclue.isSystemUser else false;
    demoUnit = builtins.hasAttr "geoclue-agent" c.systemd.user.services;
  };
  disabled = system.extendModules { modules = [ ({ lib, ... }: {
    mobile.oneplus8.gnss.enable = lib.mkForce false;
  }) ]; };
  enabled = system.extendModules { modules = [ { mobile.oneplus8.gnss.enable = true; } ]; };
in {
  deployed = system.config.mobile.oneplus8.gnss.enable;
  baseline = inspect disabled.config;
  candidate = inspect enabled.config;
}'''

results = {}
for host in ("chimera", "crystal"):
    result = json.loads(subprocess.check_output(
        ["nix", "eval", "--json", f".#nixosConfigurations.{host}",
         "--no-update-lock-file", "--apply", expression], cwd=repo, text=True,
    ))
    assert result.pop("deployed")
    baseline, candidate = result["baseline"], result["candidate"]
    assert not baseline["enabled"] and not baseline["geoclue"]
    assert candidate["enabled"] and candidate["geoclue"]
    assert candidate["mm"] != baseline["mm"]
    assert set(baseline["patches"]) <= set(candidate["patches"])
    assert {"loc-application-registration.patch", "location-setup-serialization.patch",
            "loc-session-policy.patch", "loc-assistance-transfer.patch"} <= set(candidate["patches"])
    assert baseline["killMode"] == candidate["killMode"] == "mixed"
    assert baseline["stateDirectory"] is None
    assert candidate["stateDirectory"] == "ModemManager/gnss"
    assert candidate["stateDirectoryMode"] == "0700"
    assert baseline["stopPost"] == []
    assert candidate["stopPost"] == [candidate["mm"] + "/lib/ModemManager/mm-gnss-restore"]
    assert candidate["stopTimeout"] == 75 and candidate["coreLimit"] == 0
    assert candidate["package"] in candidate["dbusPackages"]
    assert candidate["package"] in candidate["systemdPackages"]
    assert candidate["user"] and not candidate["demo"] and not candidate["demoUnit"]
    assert candidate["service"]["PrivateNetwork"]
    assert candidate["service"]["LimitCORE"] == 0
    config = configparser.ConfigParser()
    config.read_string(candidate["config"])
    assert config["agent"]["whitelist"] == "sm.puri.Phosh"
    assert config.getboolean("modem-gps", "enable")
    for section in ("network-nmea", "3g", "cdma", "wifi", "static-source"):
        assert not config.getboolean(section, "enable")
    # User applications must reach the desktop agent; no diagnostic or browser
    # allowlist is carried over from the root-only hardware probe.
    assert set(config.sections()) == {
        "agent", "modem-gps", "network-nmea", "3g", "cdma", "wifi", "static-source"}
    # The phones have other, intentionally different D-Bus/systemd packages.
    # Their GeoClue membership was verified above; compare only GNSS settings.
    for config_result in result.values():
        del config_result["dbusPackages"], config_result["systemdPackages"]
    results[host] = result

assert results["chimera"] == results["crystal"], "Shared GNSS configuration drifted"
legacy = json.loads(subprocess.check_output(
    ["nix", "eval", "--json", ".#nixosConfigurations.chimera-stage2.config",
     "--no-update-lock-file", "--apply",
     "c: { enabled = c.mobile.oneplus8.gnss.enable; mm = c.networking.modemmanager.package.outPath; }"],
    cwd=repo, text=True,
))
assert not legacy["enabled"] and legacy["mm"] == results["chimera"]["baseline"]["mm"]
print("PASS: both phones enable GNSS; shared opt-in and disabled baselines retain the expected package, agent and satellite-only policy")
