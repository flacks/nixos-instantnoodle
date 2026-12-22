#!/usr/bin/env python3
"""Ensure only the internal HiFi speaker receives extra ALSA buffering."""
from operator_flake import evaluate, parser_for

parser = parser_for(__doc__)
parser.add_argument("phones", nargs="+", metavar="CONFIG", help="Phone outputs to check")
args = parser.parse_args()

for host in args.phones:
    configs = evaluate(args, host, "c: c.services.pipewire.wireplumber.extraConfig")
    # Applying extra playback latency to voice, capture or a headset is a regression.
    buffered = [
        rule
        for config in configs.values()
        for rule in config.get("monitor.alsa.rules", [])
        if "api.alsa.headroom" in rule["actions"].get("update-props", {})
    ]
    assert buffered == [{
        "matches": [{"node.name": "alsa_output.platform-sound.HiFi__Speaker__sink"}],
        "actions": {"update-props": {"api.alsa.headroom": 480}},
    }], host
    print(f"PASS {host} buffers just the HiFi speaker")
