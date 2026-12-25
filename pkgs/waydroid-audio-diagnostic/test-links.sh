#!/usr/bin/env bash
# Replay the deltas produced by pw-dump -m. No live PipeWire or audio needed.
set -euo pipefail
cd "$(dirname "$0")"
# The snapshot starts in stereo. The replacement link arrives before its
# endpoint. A short-lived handset fallback must still be visible. A reused
# stream ID and the unrelated playback stream must not leak into the trace.
changes=$(jq -ncr -f links.jq <<'JSON'
[
 {"id":1,"type":"PipeWire:Interface:Node","info":{"props":{"node.name":"bluez_output.private","media.class":"Audio/Sink"}}},
 {"id":2,"type":"PipeWire:Interface:Node","info":{"props":{"media.class":"Stream/Output/Audio","application.process.host":"WayDroid","media.name":"ALSA Playback"}}},
 {"id":3,"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":2,"input-node-id":1}},
 {"id":4,"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":2,"input-node-id":1}},
 {"id":5,"type":"PipeWire:Interface:Node","info":{"props":{"node.name":"alsa_output.platform-sound.HiFi__Speaker__sink","media.class":"Audio/Sink"}}}
]
[{"id":3,"info":null}]
[{"id":1,"info":null}]
[{"id":1,"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":2,"input-node-id":5}}]
[{"id":1,"info":null}]
[{"id":3,"type":"PipeWire:Interface:Link","info":{"state":"negotiating","output-node-id":2,"input-node-id":1}}]
[{"id":3,"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":2,"input-node-id":1}}]
[{"id":1,"type":"PipeWire:Interface:Node","info":{"props":{"node.name":"bluez_output.private2","media.class":"Audio/Sink"}}}]
[{"id":3,"type":"PipeWire:Interface:Link","info":{"state":"paused","output-node-id":2,"input-node-id":1}}]
[{"id":2,"info":null}]
[
 {"id":2,"type":"PipeWire:Interface:Node","info":{"props":{"media.class":"Stream/Output/Audio","application.process.host":"other","media.name":"ALSA Playback"}}},
 {"id":3,"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":2,"input-node-id":5}},
 {"id":6,"type":"PipeWire:Interface:Node","info":{"props":{"media.class":"Stream/Input/Audio","application.process.host":"waydroid","media.name":"ALSA Capture"}}},
 {"id":7,"type":"PipeWire:Interface:Node","info":{"props":{"node.name":"bluez_input.private","media.class":"Audio/Source","bluez5.loopback":"true"}}},
 {"id":8,"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":7,"input-node-id":6}}
]
[{"id":9,"type":"PipeWire:Interface:Metadata","metadata":[{"key":"private","value":"private"}]}]
[{"id":7,"info":null}]
JSON
)
test "$changes" = '["playback/bluetooth"]
[]
["playback/speaker"]
[]
["playback/unresolved"]
["playback/bluetooth"]
[]
["capture/bt-loopback"]
[]'
test "$(echo '[]' | jq -ncr -f links.jq)" = '[]'
