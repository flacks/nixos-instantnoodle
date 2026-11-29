#!/usr/bin/env python3
"""Evaluate the normal charging gate and encrypted storage boundary on both phones."""
import json

from operator_flake import evaluate, parser_for

parser = parser_for(__doc__)
parser.add_argument("phones", nargs="+", metavar="CONFIG", help="Normal encrypted phone configuration")
parser.add_argument("--base", required=True, metavar="CONFIG", help="Writable base configuration without fingerprint unlock")
parser.add_argument("--mobile-source", help="Optional pre-publication Mobile NixOS input override")
args = parser.parse_args()
if args.mobile_source:
    args.override_input.append(("mobile-nixos-oneplus8", args.mobile_source))

inspect = r'''c: {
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
    chargeStart = c.mobile.oneplus8.chargeThreshold.start;
    chargeEnd = c.mobile.oneplus8.chargeThreshold.end;
    recoveryDeadline = c.systemd.timers.mobile-android-boot-deadline.timerConfig or {};
    recoveryTimeout = c.mobile.oneplus8.bootloader.automaticRecovery.timeout;
    failedAssertions = map (a: a.message) (builtins.filter (a: !a.assertion) c.assertions);
}'''


# The fingerprint kernel requires its Keymaster provider. Exercise fallback
# and standalone recovery on a separate writable base.
def extend(module):
    # The storage-only base has no camera module for the Waydroid relay.
    expression = f"""system: ({inspect}) (system.eval.extendModules {{
      modules = [ ({{ lib, ... }}: {{ mobile.oneplus8.waydroidCamera.enable = lib.mkForce false; {module} }}) ];
    }}).config"""
    return evaluate(args, args.base, expression, system=True, extra_flags=["--offline"])


normal = {name: evaluate(args, name, inspect, extra_flags=["--offline"]) for name in args.phones}
passphrase = extend("mobile.oneplus8.encryptedRoot = { enable = true; automaticUnlock = false; };")
recovery = extend("mobile.oneplus8.encryptedRoot.enable = true; mobile.boot.stage-1.standaloneRecovery = true;")
cases = [*normal.items(), ("passphrase", passphrase), ("recovery", recovery)]
for name, case in cases:
    assert not case["failedAssertions"], (name, case["failedAssertions"])
    assert (case["chargeStart"], case["chargeEnd"]) == (75, 80), name
    assert "icc_osm_l3" in case["earlyModules"], name

for name, case in [*normal.items(), ("passphrase", passphrase)]:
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
assert not passphrase["automaticUnlock"]
assert not recovery["backing"]
assert recovery["gate"]["deferredMounts"] == []
for name, case in normal.items():
    deadline = case["recoveryDeadline"]
    # Password entry and a paused generation menu may outlast the deadline.
    # The complete Phosh startup allowance begins only in normal userspace.
    assert deadline.get("OnActiveSec") == f'{case["recoveryTimeout"]}s', name
    assert "OnBootSec" not in deadline, name
print(json.dumps({"passed": True, "cases": dict(cases), "input_override": args.mobile_source}, indent=2))
