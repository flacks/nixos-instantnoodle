#!/usr/bin/env python3
"""Evaluate the normal charging gate and encrypted storage boundary on both phones."""
import argparse
import json
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--mobile-source", help="Optional pre-publication Mobile NixOS input override")
args = parser.parse_args()
repo = Path(__file__).resolve().parents[4]
expression = r'''cs: let
  inspect = c: {
    host = c.networking.hostName;
    root = c.fileSystems."/".device;
    encrypted = c.mobile.oneplus8.encryptedRoot.enable;
    automaticUnlock = c.mobile.oneplus8.encryptedRoot.automaticUnlock;
    backing = builtins.hasAttr "/run/initramfs/oneplus8-storage" c.boot.specialFileSystems;
    gate = c.mobile.boot.stage-1.battery;
    generatedGate = c.mobile.boot.stage-1.bootConfig.bootBattery or null;
    earlyModules = c.mobile.boot.stage-1.bootConfig.kernel.modules;
    earlyGovernor = c.mobile.boot.stage-1.applyCpuFreqGovernor;
    governor = c.powerManagement.cpuFreqGovernor;
    governorParams = builtins.filter (p: builtins.match "cpufreq.default_governor=.*" p != null) c.boot.kernelParams;
    governorCommand = c.systemd.services.cpufreq.serviceConfig.ExecStart or null;
    kernel = c.mobile.boot.stage-1.kernel.package.outPath;
    kernelDrv = c.mobile.boot.stage-1.kernel.package.drvPath;
    chargeStart = c.mobile.chimera.chargeThreshold.start;
    chargeEnd = c.mobile.chimera.chargeThreshold.end;
    recoveryDeadline = c.systemd.timers.mobile-android-boot-deadline.timerConfig or {};
    recoveryTimeout = c.mobile.oneplus8.bootloader.automaticRecovery.timeout;
    failedAssertions = map (a: a.message) (builtins.filter (a: !a.assertion) c.assertions);
  };
in {
  chimera = inspect cs.chimera.config;
  crystal = inspect cs.crystal.config;
  # The retained fingerprint kernel asserts that its Keymaster provider stays
  # enabled. Exercise passphrase-only storage on the shared base configuration.
  passphrase = inspect (cs."chimera-phosh-writable-root".eval.extendModules {
    modules = [ { mobile.oneplus8.encryptedRoot = {
      enable = true;
      automaticUnlock = false;
    }; } ];
  }).config;
  recovery = inspect (cs."chimera-phosh-writable-root".eval.extendModules {
    modules = [ {
      mobile.oneplus8.encryptedRoot.enable = true;
      mobile.boot.stage-1.standaloneRecovery = true;
    } ];
  }).config;
}'''
command = ["nix", "eval", "--offline", "--json", "--no-write-lock-file"]
if args.mobile_source:
    command += ["--override-input", "mobile-nixos-oneplus8", args.mobile_source]
command += [str(repo) + "#nixosConfigurations", "--apply", expression]
cases = json.loads(subprocess.check_output(command, text=True))
for name, case in cases.items():
    assert not case["failedAssertions"], (name, case["failedAssertions"])
    assert (case["chargeStart"], case["chargeEnd"]) == (75, 80), name
    assert "icc_osm_l3" in case["earlyModules"], name

for name in ["chimera", "crystal", "passphrase"]:
    case = cases[name]
    assert case["gate"]["enable"], f"{name}: shared battery boot gate must be enabled"
    assert case["generatedGate"] == case["gate"], name
    assert case["encrypted"] and case["root"] == "/dev/mapper/mobile-root", name
    assert case["backing"], name
    assert case["gate"]["deferredMounts"] == ["/run/initramfs/oneplus8-storage"], name
    assert (case["gate"]["minimumCapacity"], case["gate"]["resumeCapacity"]) == (5, 5), name
    assert case["gate"]["minimumVoltage"] == 3600000, name
    assert case["gate"]["displayTimeoutSeconds"] == 10, name
    assert case["gate"]["brightnessPercent"] == 5, name
    assert case["gate"]["unplugGraceSeconds"] == 10, name
    assert case["earlyGovernor"] and case["governor"] == "schedutil", name
    assert case["governorParams"] == ["cpufreq.default_governor=schedutil"], name
    assert "--governor schedutil" in case["governorCommand"], name
assert not cases["passphrase"]["automaticUnlock"]
assert not cases["recovery"]["backing"]
assert cases["recovery"]["gate"]["deferredMounts"] == []
for name in ["chimera", "crystal"]:
    deadline = cases[name]["recoveryDeadline"]
    # Password entry and a paused generation menu may outlast the deadline.
    # The complete Phosh startup allowance begins only in normal userspace.
    assert deadline.get("OnActiveSec") == f'{cases[name]["recoveryTimeout"]}s', name
    assert "OnBootSec" not in deadline, name
print(json.dumps({"passed": True, "cases": cases, "input_override": args.mobile_source}, indent=2))
