"""Keep accepted PipeWire call endpoints in ordinary phone configurations."""

from operator_flake import evaluate, parser_for

parser = parser_for(__doc__)
parser.add_argument("--profile", metavar=("CONFIG", "PCM_TRIAL"), nargs=2, action="append", required=True,
                    help="Normal phone output and its PCM trial (repeat for other phones)")
args = parser.parse_args()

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

for ordinary, trial_config in args.profile:
    results = {}
    for name, trial in ((ordinary, False), (trial_config, True)):
        c = results[name] = evaluate(args, name, expression)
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
    assert results[ordinary]["kernel"] == results[trial_config]["kernel"], ordinary

print(
    "PASS: ordinary and explicit PCM outputs retain matching kernels and exclude automatic probing; ordinary outputs retain the selector"
)
