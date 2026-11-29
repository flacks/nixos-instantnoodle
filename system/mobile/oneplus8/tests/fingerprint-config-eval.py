#!/usr/bin/env python3
"""Check fingerprint services with both unlock methods on the operator flake."""

import json

from operator_flake import evaluate, parser_for

parser = parser_for(__doc__)
parser.add_argument("phones", metavar="CONFIG", nargs="+", help="Phone output with fingerprint unlock enabled")
args = parser.parse_args()

expression = r'''system: let
  inspect = automatic: let
    c = (system.extendModules {
      modules = [{ mobile.oneplus8.encryptedRoot.automaticUnlock = automatic; }];
    }).config;
    boot = c.mobile.boot.stage-1.bootConfig;
  in {
    inherit automatic;
    enabled = c.module.services.oneplus8-fingerprint-development.enable;
    backend = c.module.services.oneplus8-fingerprint-development.backend.enable;
    lockscreen = c.mobile.phosh.fingerprint.enable;
    keyRelease = c.mobile.oneplus8.keymasterUnlock.enable;
    passwordFallback = boot.luksDevices.mobile-root.fallbackToPassword;
    provider = boot.luksUnlockProviders ? mobile-root;
    root = c.fileSystems."/".device;
    modules = c.boot.kernelModules;
    modprobe = c.boot.extraModprobeConfig;
    services = builtins.attrNames c.systemd.services;
    conditions = map (name: c.systemd.services.${name}.unitConfig.ConditionPathIsDirectory)
      [ "oneplus8-fingerprint-setup" "qsee-supplicant" "fprintd" ];
    pam = c.security.pam.services.phosh-fingerprint.text;
    kernel = c.mobile.boot.stage-1.kernel.package.outPath;
    kernelDrv = c.mobile.boot.stage-1.kernel.package.drvPath;
    failedAssertions = map (a: a.message) (builtins.filter (a: !a.assertion) c.assertions);
  };
in map inspect [ true false ]'''
cases = [
    {"host": host, **case}
    for host in args.phones
    for case in evaluate(args, host, expression, system=True, extra_flags=["--impure"])
]
for case in cases:
    assert not case["failedAssertions"], case
    assert case["enabled"] and case["backend"] and case["lockscreen"], case
    assert case["keyRelease"] == case["provider"] == case["automatic"], case
    assert case["passwordFallback"] and case["root"] == "/dev/mapper/mobile-root", case
    assert {"qseecom_checked_tee", "oneplus8_fingerprint_power"} <= set(case["modules"])
    assert "options qseecom_checked_tee allow_keymaster=1 load_buffer_size=16777216" in case["modprobe"]
    assert {"qsee-supplicant", "oneplus8-fingerprint-setup", "fprintd"} <= set(case["services"])
    assert case["conditions"] == [[
        "/var/lib/oneplus8-fingerprint-development/firmware",
        "/var/lib/oneplus8-fingerprint-development/state",
    ]] * 3
    assert "auth requisite" in case["pam"] and "pam_fprintd.so" in case["pam"]
for automatic, manual in zip(cases[::2], cases[1::2]):
    assert automatic["kernel"] == manual["kernel"]
    assert automatic["kernelDrv"] == manual["kernelDrv"]
print(json.dumps({"passed": True, "cases": [
    {key: case[key] for key in ("host", "automatic", "kernel", "kernelDrv")}
    for case in cases
]}, indent=2))
