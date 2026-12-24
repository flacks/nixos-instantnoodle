#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
check=$(jq -ce -f snapshot.jq <<'JSON'
[
  {"type":"PipeWire:Interface:Device","info":{"props":{"device.api":"bluez5","device.alias":"private"},"params":{"Profile":[{"name":"headset-head-unit-msbc"}]}}},
  {"type":"PipeWire:Interface:Device","info":{"props":{"device.api":"bluez5"},"params":{"Profile":[{"name":"a2dp-sink-sbc"}]}}},
  {"type":"PipeWire:Interface:Device","info":{"props":{"device.name":"alsa_card.platform-sound"},"params":{"Route":[{"direction":"Output","name":"[Out] Earpiece"},{"direction":"Input","name":"private"}]}}},
  {"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"media.class":"Stream/Input/Audio","media.name":"private"}}},
  {"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"media.class":"Audio/Source","node.name":"bluez_input.private"}}},
  {"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"media.class":"Audio/Sink","node.name":"bluez_output.private"}}},
  {"type":"PipeWire:Interface:Node","info":{"state":"idle","props":{"media.class":"Stream/Input/Audio"}}}
]
JSON
)
test "$check" = '{"profiles":["a2dp","headset"],"handset":["earpiece"],"capture":1,"bt_playback":1,"bt_microphone":1}'
test "$(echo '[]' | jq -ce -f snapshot.jq)" = '{"profiles":[],"handset":[],"capture":0,"bt_playback":0,"bt_microphone":0}'
