"""Ensure ordinary phone rebuilds retain native voice support."""

import json
import subprocess
from pathlib import Path

repo = Path(__file__).resolve().parents[4]
expression = """c: {
  voice = c.mobile.development.voiceAudio;
  runtime = c.mobile.oneplus8.voiceRuntime.enable;
  prepare = c.mobile.oneplus8.voiceRuntime.prepareAtBoot;
  ims = c.mobile.oneplus8.ims.enable;
  imsTargets = c.systemd.services.oneplus8-ims.wantedBy or [];
  calls = c.programs.calls.enable;
  kernel = c.mobile.boot.stage-1.kernel.package.drvPath;
  modulesKernel = c.boot.kernelPackages.kernel.drvPath;
  compiler = c.mobile.boot.stage-1.kernel.package.makeFlags;
  runtimeTargets = c.systemd.services.oneplus8-voice-runtime.wantedBy or [];
  runtimeRequires = c.systemd.services.oneplus8-voice-runtime.requires or [];
  hostPCM = c.mobile.development.voiceHostPCM;
  pcm = c.mobile.oneplus8.voicePCM.enable;
  selector = c.mobile.oneplus8.voicePCM.routeExecutor.enable;
  routeTargets = c.systemd.services.oneplus8-voice-route.wantedBy or [];
  routeBinds = c.systemd.services.oneplus8-voice-route.bindsTo or [];
  firmwarePrepared = c.systemd.services.embedded-sdx55-runtime.serviceConfig.RemainAfterExit or false;
  firmwareRestartOnSwitch = c.systemd.services.embedded-sdx55-runtime.restartIfChanged;
  preparation = c.system.build.oneplus8VoiceBootManifest.outPath or null;
  calibration = c.system.build.oneplus8VoiceModules.outPath or null;
  toplevel = c.system.build.toplevel.drvPath;
}"""

results = {}
for host in ("chimera", "crystal"):
    output = subprocess.check_output(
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
    c = results[host] = json.loads(output)
    assert c["voice"] and c["runtime"] and c["prepare"] and c["ims"] and c["calls"], (
        host
    )
    assert "ModemManager.service" in c["imsTargets"], (
        f"{host}: recovered provider cannot start IMS"
    )
    assert c["kernel"] == c["modulesKernel"], host
    assert "-linux-oneplus8-voice-" in c["kernel"], host
    assert any("ccache-links-wrapper" in flag for flag in c["compiler"]), host
    assert "multi-user.target" in c["runtimeTargets"], host
    assert "ModemManager.service" in c["runtimeTargets"], (
        f"{host}: recovered provider cannot start voice"
    )
    assert c["hostPCM"] and c["pcm"] and c["selector"], (
        f"{host}: ordinary rebuild loses PipeWire call routing"
    )
    assert "ModemManager.service" in c["routeTargets"], (
        f"{host}: recovered provider cannot start selector"
    )
    assert (
        "ModemManager.service" in c["routeBinds"]
        and "oneplus8-voice-runtime.service" in c["routeBinds"]
    ), host
    assert "oneplus8-voice-prepare.service" in c["runtimeRequires"], host
    assert c["firmwarePrepared"], f"{host}: completed firmware preparation is replayed"
    assert not c["firmwareRestartOnSwitch"], (
        f"{host}: configuration switches restart firmware preparation"
    )
    assert c["preparation"] and c["calibration"], host
    alias = subprocess.check_output(
        [
            "nix",
            "eval",
            "--raw",
            f".#nixosConfigurations.{host}-encrypted-root.config.system.build.toplevel.drvPath",
            "--no-update-lock-file",
        ],
        cwd=repo,
        text=True,
    )
    assert alias == c["toplevel"], f"{host}: encrypted-root alias loses native voice"

# Chimera's tracing configuration deliberately differs from Crystal's kernel.
# Each phone must bind its own boot image and modules to the same derivation.
print(
    "PASS: normal phone outputs retain shared native voice, "
    "boot preparation and matching kernels"
)
