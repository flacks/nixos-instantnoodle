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
test "$check" = '{"defaults":[],"direct":[],"profiles":["a2dp","headset"],"handset":["earpiece"],"capture":1,"bt_playback":1,"bt_microphone":1}'
test "$(echo '[]' | jq -ce -f snapshot.jq)" = '{"defaults":[],"direct":[],"profiles":[],"handset":[],"capture":0,"bt_playback":0,"bt_microphone":0}'

# Preserve only fixed categories from known producers. A reset can arrive
# entirely between successive link samples.
events=$(jq -r -f events.jq <<'JSON'
{"__REALTIME_TIMESTAMP":"11000000","_TRANSPORT":"kernel","MESSAGE":"Bluetooth: hci0: QCA collecting dump of size:458752"}
{"__REALTIME_TIMESTAMP":"12600000","_SYSTEMD_UNIT":"bluetooth.service","MESSAGE":"src/profile.c:ext_io_disconnected() Unable to get Hands-Free voice gateway data for 11:22:33:44:55:66: Transport endpoint is not connected"}
{"__REALTIME_TIMESTAMP":"12700000","_SYSTEMD_UNIT":"bluetooth.service","MESSAGE":"src/profile.c:ext_io_disconnected() Unable to get other data: Transport endpoint is not connected"}
{"__REALTIME_TIMESTAMP":"12800000","_TRANSPORT":"kernel","MESSAGE":"Bluetooth: hci0: Frame reassembly failed (-84)"}
{"__REALTIME_TIMESTAMP":"14140000","_TRANSPORT":"kernel","MESSAGE":"Bluetooth: hci0: QCA setup on UART is completed"}
{"__REALTIME_TIMESTAMP":"22000000","_SYSTEMD_UNIT":"bluetooth.service","MESSAGE":"profiles/audio/a2dp.c:load_remote_sep() Unable to load LastUsed: rseid 1 not found"}
{"__REALTIME_TIMESTAMP":"23000000","_SYSTEMD_USER_UNIT":"wireplumber.service","MESSAGE":"private: Could not find valid non-headset profile, not switching"}
{"__REALTIME_TIMESTAMP":"24000000","_SYSTEMD_USER_UNIT":"wireplumber.service","MESSAGE":"Could not find valid headset profile, not switching"}
{"__REALTIME_TIMESTAMP":"25000000","_SYSTEMD_UNIT":"bluetooth.service","MESSAGE":"profiles/audio/avdtp.c:cancel_request() Request timed out"}
{"__REALTIME_TIMESTAMP":"26000000","_TRANSPORT":"kernel","MESSAGE":[0,1,2]}
{"__REALTIME_TIMESTAMP":"private","_TRANSPORT":"kernel","MESSAGE":"Bluetooth: hci0: QCA collecting dump of size:123"}
{"__REALTIME_TIMESTAMP":"27000000","_TRANSPORT":"journal","MESSAGE":"Bluetooth: hci0: QCA collecting dump of size:123"}
{"__REALTIME_TIMESTAMP":"28000000","_TRANSPORT":"kernel","MESSAGE":"other: private"}
JSON
)
test "$events" = '11 radio=dump-start
12.6 radio=handsfree-disconnected
12.8 radio=frame-error
14.14 radio=uart-ready
22 radio=media-endpoint-missing
23 radio=media-profile-missing
24 radio=headset-profile-missing
25 radio=avdtp-timeout'

# Shared timeline with the graph samples, including a fractional start.
offset=$(jq -r --argjson origin 1900000 -f events.jq <<'JSON'
{"__REALTIME_TIMESTAMP":"2100540","_TRANSPORT":"kernel","MESSAGE":"Bluetooth: hci0: command tx timeout"}
JSON
)
test "$offset" = '0.20054 radio=controller-timeout'

# A2DP output with phone microphone. The Sound panel's two monitor streams
# and idle Bluetooth input loopback do not establish a real headset mic.
graph=$(jq -ce -f snapshot.jq <<'JSON'
[
  {"type":"PipeWire:Interface:Metadata","props":{"metadata.name":"default"},"metadata":[
    {"subject":0,"key":"default.audio.sink","value":{"name":"bluez_output.private"}},
    {"subject":0,"key":"default.audio.source","value":{"name":"alsa_input.platform-sound.HiFi"}},
    {"subject":5,"key":"default.audio.source","value":{"name":"private"}}]},
  {"type":"PipeWire:Interface:Node","id":1,"info":{"state":"running","props":{"media.class":"Audio/Source","node.name":"alsa_input.platform-sound.HiFi"}}},
  {"type":"PipeWire:Interface:Node","id":2,"info":{"state":"running","props":{"media.class":"Stream/Input/Audio","application.name":"ALSA plug-in [private]"}}},
  {"type":"PipeWire:Interface:Node","id":3,"info":{"state":"running","props":{"media.class":"Stream/Input/Audio","stream.monitor":true}}},
  {"type":"PipeWire:Interface:Node","id":4,"info":{"state":"running","props":{"media.class":"Audio/Sink","node.name":"bluez_output.private"}}},
  {"type":"PipeWire:Interface:Node","id":5,"info":{"state":"running","props":{"media.class":"Stream/Output/Audio","media.name":"ALSA Playback"}}},
  {"type":"PipeWire:Interface:Node","id":6,"info":{"state":"running","props":{"media.class":"Audio/Source","node.name":"bluez_input.private","bluez5.loopback":"true"}}},
  {"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":1,"input-node-id":2}},
  {"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":4,"input-node-id":3}},
  {"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":5,"input-node-id":4}},
  {"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":5,"input-node-id":4}},
  {"type":"PipeWire:Interface:Link","info":{"state":"paused","output-node-id":6,"input-node-id":2}}
]
JSON
)
test "$graph" = '{"defaults":["in/handset","out/bluetooth"],"direct":["capture/alsa/handset","playback/alsa/bluetooth"],"profiles":[],"handset":[],"capture":1,"bt_playback":1,"bt_microphone":0}'

# WirePlumber presents a loopback and the actual SCO source as distinct nodes.
loop=$(jq -ce -f snapshot.jq <<'JSON'
[
  {"type":"PipeWire:Interface:Node","id":1,"info":{"state":"running","props":{"media.class":"Audio/Source","node.name":"bluez_input.private","bluez5.loopback":true}}},
  {"type":"PipeWire:Interface:Node","id":2,"info":{"state":"running","props":{"media.class":"Stream/Input/Audio","media.name":"ALSA Capture","application.process.host":"WayDroid"}}},
  {"type":"PipeWire:Interface:Node","id":3,"info":{"state":"running","props":{"media.class":"Audio/Source/Internal","node.name":"bluez_input.private.0","device.api":"bluez5"}}},
  {"type":"PipeWire:Interface:Link","info":{"state":"active","output-node-id":1,"input-node-id":2}}
]
JSON
)
test "$loop" = '{"defaults":[],"direct":["capture/waydroid/bt-loopback"],"profiles":[],"handset":[],"capture":1,"bt_playback":0,"bt_microphone":1}'

bash ./test-links.sh

test "$(printf 'Device first\n\033[1;30mDevice second\033[0m\n[CHG] Device third\n' | awk -f connected.awk)" = 2
test "$(awk -f connected.awk </dev/null)" = 0
