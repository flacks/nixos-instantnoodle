#!/usr/bin/env python3
"""Check shared phone behavior and separate identities through Nix evaluation."""
import json
from pathlib import Path
import subprocess

repo = Path(__file__).resolve().parents[4]
expression = '''c: {
  hostname = c.networking.hostName;
  root = c.mobile.chimera.rootfs;
  persistent = !c.mobile.chimera.volatileState.enable && !c.mobile.chimera.networkRootfs.enable;
  workload = c.systemd.slices."${c.networking.hostName}-nix-workload".sliceConfig;
  ingress = map (name: c.systemd.services.${name}.serviceConfig.Slice) [ "adbd" "sshd" "nix-daemon" ];
  builder = c.module.build-server.enable or false;
  shared = {
    kernel = c.mobile.boot.stage-1.kernel.package.drvPath;
    compiler = c.mobile.boot.stage-1.kernel.package.makeFlags;
    bluetooth = c.hardware.bluetooth.enable;
    bluetoothUnit = c.systemd.services.bluetooth.serviceConfig;
    bluetoothAddress = c.systemd.services.oneplus8-bluetooth-address.serviceConfig;
    bluetoothRequires = c.systemd.services.bluetooth.requires;
    bootBrightness = c.mobile.oneplus8.bootBrightnessPercent;
    bootBrightnessUnit = c.systemd.services.oneplus8-boot-brightness.serviceConfig;
    bootBrightnessOrder = {
      inherit (c.systemd.services.oneplus8-boot-brightness) before after wants wantedBy;
    };
    audio = c.systemd.services.chimera-audio-probe.serviceConfig;
    capture = c.services.pipewire.wireplumber.extraConfig;
    firmware = c.environment.etc."embedded-sdx55/firmware".source;
    profiles = c.networking.networkmanager.ensureProfiles.profiles;
    tailscale = c.module.services.tailscale.enable;
    limits = map (name: c.systemd.slices.${name}.sliceConfig) [ "user" "system" "machine" "capsule" ];
    dconf = map (d: { inherit (d) settings locks; }) c.programs.dconf.profiles.user.databases;
  };
}'''

results = {}
for host in ("chimera", "crystal"):
    output = subprocess.check_output(
        ["nix", "eval", "--json", f".#nixosConfigurations.{host}.config",
         "--no-update-lock-file", "--apply", expression], cwd=repo, text=True,
    )
    c = results[host] = json.loads(output)
    assert c["hostname"] == host
    assert c["persistent"] and not c["root"]["useSquashfs"]
    assert c["root"]["label"] == f"{host.upper()}_ROOT_RW"
    assert c["ingress"] == [f"{host}-nix-workload.slice"] * 3
    assert c["shared"]["bluetooth"] and c["shared"]["tailscale"]
    assert "oneplus8-bluetooth-address.service" in c["shared"]["bluetoothRequires"]
    assert any("ccache-links-wrapper" in flag for flag in c["shared"]["compiler"])
    canonical = subprocess.check_output(
        ["nix", "eval", "--raw", f".#nixosConfigurations.{host}.config.system.build.toplevel.drvPath"],
        cwd=repo, text=True,
    )
    alias = subprocess.check_output(
        ["nix", "eval", "--raw", f".#nixosConfigurations.{host}-phosh-writable-root.config.system.build.toplevel.drvPath"],
        cwd=repo, text=True,
    )
    assert canonical == alias, f"{host}: canonical and compatibility outputs diverged"

a, b = results["chimera"], results["crystal"]
assert a["root"]["partitionID"] != b["root"]["partitionID"]
assert a["builder"] and not b["builder"]
assert a["workload"] == b["workload"]
assert a["shared"] == b["shared"], "Shared phone behavior drifted"
print("PASS: shared hardware, desktop, carrier, ccache and memory policy; distinct identities and roles")
