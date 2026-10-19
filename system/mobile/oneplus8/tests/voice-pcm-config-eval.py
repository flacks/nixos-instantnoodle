"""Keep accepted PipeWire call endpoints in ordinary phone configurations."""

import json
import subprocess
from pathlib import Path

repo = Path(__file__).resolve().parents[4]
expression = """c: {
  enabled = c.mobile.oneplus8.voicePCM.enable;
  hostPCM = c.mobile.development.voiceHostPCM;
  selector = c.mobile.oneplus8.voicePCM.routeExecutor.enable;
  runtime = c.mobile.oneplus8.voiceRuntime.enable;
  prepare = c.mobile.oneplus8.voiceRuntime.prepareAtBoot;
  kernel = c.mobile.boot.stage-1.kernel.package.drvPath;
  modulesKernel = c.boot.kernelPackages.kernel.drvPath;
  compiler = c.mobile.boot.stage-1.kernel.package.makeFlags;
  stage1 = c.mobile.boot.stage-1.kernel.modules;
  service = if c.mobile.oneplus8.voicePCM.enable then {
    inherit (c.systemd.services.oneplus8-voice-pcm) requires after before;
  } else null;
  runtimeRequires = c.systemd.services.oneplus8-voice-runtime.requires;
  rules = c.services.pipewire.wireplumber.extraConfig."52-oneplus8-modem-pcm" or null;
  package = c.system.build.oneplus8VoicePCM.drvPath or null;
  pipewireTool = c.system.build.oneplus8VoicePipeWire.drvPath or null;
  toplevel = c.system.build.toplevel.drvPath;
}"""

results = {}
for host in ("chimera", "crystal"):
    for trial in (False, True):
        name = host + ("-host-pcm-trial" if trial else "")
        output = subprocess.check_output(
            [
                "nix",
                "eval",
                "--json",
                f".#nixosConfigurations.{name}.config",
                "--no-update-lock-file",
                "--apply",
                expression,
            ],
            cwd=repo,
            text=True,
        )
        c = results[name] = json.loads(output)
        assert c["enabled"] and c["hostPCM"], name
        assert c["selector"] == (not trial), name
        assert c["runtime"] and c["prepare"], name
        assert c["kernel"] == c["modulesKernel"], name
        assert any("ccache-links-wrapper" in flag for flag in c["compiler"]), name
        assert "q6voice_pcm" in c["stage1"], name
        assert c["package"] and c["service"] and c["rules"] and c["pipewireTool"], name
        if c["enabled"]:
            assert c["service"]["requires"] == ["oneplus8-voice-prepare.service"], name
            assert "oneplus8-voice-pcm.service" in c["runtimeRequires"], name
            rule = c["rules"]["monitor.alsa.rules"][0]
            assert rule["matches"] == [{"api.alsa.card.name": "Modem Voice"}], name
            assert rule["actions"]["update-props"]["device.disabled"] is True, name
        else:
            assert "oneplus8-voice-pcm.service" not in c["runtimeRequires"], name
    assert results[host]["kernel"] == results[host + "-host-pcm-trial"]["kernel"], host

print(
    "PASS: ordinary and explicit PCM outputs retain matching kernels and exclude automatic probing; ordinary outputs retain the selector"
)
