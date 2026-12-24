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
