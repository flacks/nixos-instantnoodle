#!/usr/bin/env python3
"""Check fingerprint services with both unlock methods on the operator flake."""

import argparse
import json
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--flake", default=".", help="Flake exporting chimera and crystal")
parser.add_argument("--override-input", nargs=2, action="append", default=[], metavar=("INPUT", "REF"))
args = parser.parse_args()

expression = r'''cs: let
  inspect = host: automatic: let
    c = (cs.${host}.extendModules {
      modules = [{ mobile.oneplus8.encryptedRoot.automaticUnlock = automatic; }];
    }).config;
    boot = c.mobile.boot.stage-1.bootConfig;
  in {
    inherit host automatic;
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
in builtins.concatMap (host: map (inspect host) [ true false ]) [ "chimera" "crystal" ]'''
command = ["nix", "eval", "--impure", "--json", "--no-update-lock-file"]
for name, ref in args.override_input:
    command += ["--override-input", name, ref]
command += [args.flake + "#nixosConfigurations", "--apply", expression]
cases = json.loads(subprocess.check_output(command, text=True))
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
