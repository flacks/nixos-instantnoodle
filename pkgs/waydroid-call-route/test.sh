#!/usr/bin/env bash
# Private PipeWire daemon with only null devices. The WirePlumber "policy"
# profile does not run hardware monitors. No system or user files are edited.
set -euo pipefail
cd "$(dirname "$0")"
if [[ ${1-} != private ]]; then
  exec dbus-run-session -- bash ./test.sh private
fi
work=$(mktemp -d)
export HOME="$work" XDG_RUNTIME_DIR="$work" PIPEWIRE_RUNTIME_DIR="$work"
export XDG_CONFIG_HOME="$work/config" XDG_STATE_HOME="$work/state"
export XDG_DATA_HOME="$work/data" XDG_CONFIG_DIRS="$work/empty"
unset PIPEWIRE_REMOTE PIPEWIRE_CORE PIPEWIRE_PROPS PULSE_SERVER PIPEWIRE_CONFIG_DIR
unset WIREPLUMBER_CONFIG_DIR WIREPLUMBER_DATA_DIR WIREPLUMBER_CONFIG_FILE
mkdir -p "$XDG_CONFIG_HOME/wireplumber/wireplumber.conf.d" "$XDG_DATA_HOME/wireplumber/scripts" "$work/empty"
cleanup(){
  for pid in ${hardware:-} ${ordinary:-} ${mon:-} ${play:-} ${cap:-} ${wp:-} ${pw:-}; do kill "$pid" 2>/dev/null || :; done
  wait || :
  rm -rf "$work"
}
trap cleanup EXIT
trap 'tail -20 "$work/wp" >&2 || :; pw-link -l >&2 || :' ERR
pipewire >"$work/pw" 2>&1 & pw=$!
for _ in {1..50}; do [[ ! -S "$work/pipewire-0" ]] || break; sleep 0.1; done
test -S "$work/pipewire-0" || { cat "$work/pw"; exit 2; }
cp call-route.lua "$XDG_DATA_HOME/wireplumber/scripts/"
cp test.conf "$XDG_CONFIG_HOME/wireplumber/wireplumber.conf.d/"
wireplumber -p policy >"$work/wp" 2>&1 & wp=$!
sleep 0.7
kill -0 "$wp"

sink(){
  pw-cli create-node adapter "{ factory.name=support.null-audio-sink node.name=$1 media.class=Audio/Sink object.linger=true audio.position=[ FL FR ] priority.session=$2 ${3:-} }" >/dev/null
  sleep 0.2
}
field(){
  pw-dump | jq -er --arg name "$1" --arg key "$2" '
    .[]|select(.type=="PipeWire:Interface:Node" and .info.props."node.name"==$name)
    | if $key=="id" then .id else .info.props."object.serial" end'
}
expect(){
  local output
  for _ in {1..40}; do
    output=$(pw-link -l)
    if [[ "$output" == *"$1"* ]]; then return 0; fi
    sleep 0.05
  done
  echo "Link missing: $1" >&2
  return 1
}
request(){
  pw-metadata "$(field "$1" id)" waydroid.call.route "$(field "$1" serial):$2:$(field "$3" serial)" Spa:String >/dev/null
}
clear_route(){
  pw-metadata -d "$(field "$1" id)" waydroid.call.route >/dev/null
}
missing_target(){
  local id missing
  id=$(field "$1" id)
  missing="$(field "$1" serial):$2:4294967294"
  pw-metadata "$id" waydroid.call.route "$missing" Spa:String >/dev/null
  sleep 0.2
  test -z "$(pw-link -l | grep -F "$1:" || :)"
  pw-dump | jq -e --arg missing "$missing" --argjson stream "$id" '
    [.[]|select(.type=="PipeWire:Interface:Metadata")|.metadata[]?
     |select(.subject==$stream and (.key=="waydroid.call.unresolved" or .key=="waydroid.call.accepted"))
     |[.key,.value]] == [["waydroid.call.unresolved",$missing]]' >/dev/null
}

speaker=alsa_output.platform-sound.HiFi__Speaker__sink
mic=alsa_input.platform-sound.HiFi__Mic1__source
sink "$speaker" 100
sink bluez_output.mock.1 150 'api.bluez5.address=mock device.id=88'
pw-cli create-node adapter "{ factory.name=support.null-audio-sink node.name=$mic media.class=Audio/Source/Virtual object.linger=true audio.position=[ MONO ] priority.session=100 }"
headset_input(){
  pw-cli create-node adapter "{ factory.name=support.null-audio-sink node.name=$1 media.class=Audio/Source/Virtual object.linger=true audio.position=[ MONO ] priority.session=$2 bluez5.loopback=true device.id=88 }"
  sleep 0.2
}
headset_input bluez_input.mock 80
# Refuse to run if this graph has any source outside the test.
pw-dump | jq -e --arg mic "$mic" '
  [.[]|select(.type=="PipeWire:Interface:Node")|.info.props
   |select((."media.class"//"")|startswith("Audio/Source"))|."node.name"]|sort == [$mic,"bluez_input.mock"]' >/dev/null
start_guest(){
  pw-cat -p --raw -P '{ application.process.host = "waydroid" media.name = "ALSA Playback" node.name = "guest-stream" }' - </dev/zero >"$work/client" 2>&1 & play=$!
}
start_guest
pw-cat -r --raw --channels 1 -P '{ application.process.host = "waydroid" media.name = "ALSA Capture" node.name = "guest-input" }' - >/dev/null 2>"$work/input" & cap=$!
expect '|-> bluez_output.mock.1:'
expect "|<- $mic:"
if [[ -n ${PAIR_PYTHON:-} ]]; then
  pw-cli create-node adapter '{ factory.name=support.null-audio-sink node.name=bluez_input.mock.0 media.class=Audio/Source/Virtual object.linger=true audio.position=[ MONO ] priority.session=1 device.id=88 }'
  sleep 0.25
  pw-cat -r --raw --channels 1 --target bluez_input.mock.0 - >/dev/null 2>"$work/physical" & hardware=$!
  sleep 0.25
  "$PAIR_PYTHON" -B test_pair.py
  if [[ -n ${PICKER_TEST:-} ]]; then "$PICKER_TEST" "$PWD/test_picker.py" "${PICKER_MODE:---auto}"; fi
  exit
fi
# Wrong serial cannot retarget a reused node ID.
pw-metadata "$(field guest-stream id)" waydroid.call.route "0:speaker:$(field "$speaker" serial)" Spa:String >/dev/null
sleep 0.2
expect '|-> bluez_output.mock.1:'
request guest-stream speaker "$speaker"
expect "|-> $speaker:"
# A missing replacement cannot retain the old speaker acknowledgement.
missing_target guest-stream bluetooth
request guest-stream bluetooth bluez_output.mock.1
expect '|-> bluez_output.mock.1:'
request guest-input headset bluez_input.mock
expect '|<- bluez_input.mock:'
# A missing capture target must keep the mic closed until a fresh selection.
missing_target guest-input headset
request guest-input headset bluez_input.mock
expect '|<- bluez_input.mock:'
pw-dump | jq -e '[.[]|select(.type=="PipeWire:Interface:Metadata")|.metadata[]?|select(.key=="waydroid.call.unresolved")]|length==0' >/dev/null
# Watch every new link while the Bluetooth sink is gone. An unrelated
# higher-priority sink must not attract the protected stream either.
stdbuf -oL pw-link -lm >"$work/changes" & mon=$!
sleep 0.2
pw-cli destroy "$(field bluez_output.mock.1 id)"
sink bluez_output.other.1 200 'api.bluez5.address=other'
test -z "$(pw-link -l | grep -F 'guest-stream:' || :)"
expect '|<- bluez_input.mock:'
sink bluez_output.mock.2 90 'api.bluez5.address=mock device.id=88'
expect '|-> bluez_output.mock.2:'
# Losing the selected input must not open the handset mic, even if another
# headset starts advertising a suitable loopback in the meantime.
pw-cli destroy "$(field bluez_input.mock id)"
headset_input bluez_input.other 95
test -z "$(pw-link -l | grep -F 'guest-input:' || :)"
headset_input bluez_input.mock 80
expect '|<- bluez_input.mock:'
# As on the phone, release the mic before returning the output to stereo.
request guest-input phone "$mic"
expect "|<- $mic:"
pw-dump | jq -e '[.[]|select(.type=="PipeWire:Interface:Metadata")|.metadata[]?|select(.key=="waydroid.call.accepted")]|length==2' >/dev/null
clear_route guest-input
pw-cli destroy "$(field bluez_output.mock.2 id)"
sleep 0.2
test -z "$(pw-link -l | grep -F 'guest-stream:' || :)"
sink bluez_output.mock.1 90 'api.bluez5.address=mock device.id=88'
expect '|-> bluez_output.mock.1:'
kill "$mon"
wait "$mon" || :
unset mon
# Inspect additions, including short-lived links between snapshots. Expect
# both playback profiles, the new mic and exactly one explicit mic release.
awk '
  /^[+*-][^ ]/ {
    out = /^[+*]guest-stream:/
    capture = /^[+*]guest-input:/
    next
  }
  out && /^[+] +[|]-> / {
    if (/bluez_output[.]mock[.]1:/) {
      if (!voice) stereo++
      else if (handset) restored++
      else bad++
    }
    else if (/bluez_output[.]mock[.]2:/ && stereo && !restored) voice++
    else bad++
  }
  capture && /^[+] +[|]<- / {
    if (/bluez_input[.]mock:/) headset++
    else if (/alsa_input[.]/ && headset >= 2) handset++
    else bad++
  }
  END {
    if (bad || !stereo || !voice || !restored || headset < 2 || handset != 1) {
      print "Unexpected or incomplete profile transition trace"
      exit 1
    }
  }
' "$work/changes"
# A different stream, even with a copied request, must retain normal routing.
pw-cat -p --raw -P '{ application.process.host = "desktop" media.name = "ALSA Playback" node.name = "ordinary" }' - </dev/zero >"$work/ordinary" 2>&1 & ordinary=$!
expect '|-> bluez_output.other.1:'
request ordinary speaker "$speaker"
sleep 0.15
expect '|-> bluez_output.other.1:'
expect '|-> bluez_output.mock.1:'
test -z "$(pw-link -l | grep -F "$speaker:" || :)"
clear_route ordinary
# Multiple outputs advertising the selected identity are ambiguous.
sink bluez_output.mock.3 95 'api.bluez5.address=mock device.id=88'
test -z "$(pw-link -l | grep -F 'guest-stream:' || :)"
pw-cli destroy "$(field bluez_output.mock.3 id)"
expect '|-> bluez_output.mock.1:'
clear_route guest-stream
expect '|<- guest-stream:'
test -z "$(pw-link -l | grep -F 'bluez_output.mock.1:' || :)"
expect '|-> bluez_output.other.1:'
# End the original stream with a speaker selection still set. No route
# may be applied to the next Android stream, even when IDs are recycled.
kill "$ordinary"
wait "$ordinary" || :
unset ordinary
request guest-stream speaker "$speaker"
expect "|-> $speaker:"
old=$(field guest-stream serial)
kill "$play"
wait "$play" || :
unset play
start_guest
expect '|-> bluez_output.other.1:'
test "$(field guest-stream serial)" != "$old"
test -z "$(pw-link -l | grep -F "$speaker:" || :)"
pw-dump | jq -e '[.[]|select(.type=="PipeWire:Interface:Metadata")|.metadata[]?|select(.key|startswith("waydroid.call."))]|length==0' >/dev/null
if grep -Ei 'lua.*error|stack traceback' "$work/wp"; then exit 1; fi
echo "Virtual speaker, stereo round trip, competing devices, mic loss, release and teardown passed"
