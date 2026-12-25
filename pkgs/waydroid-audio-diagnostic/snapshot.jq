# Only return fixed categories. Never export device or process identifiers.
# Follow only active, direct links. Filter and loopback nodes are endpoints
# here, not proof that a hardware device downstream is passing sound.
def node: .[] | select(.type == "PipeWire:Interface:Node" and .info.state == "running");
def loopback: (."bluez5.loopback" | tostring) == "true";
def capture: ."media.class" == "Stream/Input/Audio" and
             (."stream.monitor" | tostring) != "true" and (loopback | not);
def endpoint:
  if loopback then "bt-loopback"
  elif (."node.name" // "" | test("^bluez_(input|output)\\.")) then "bluetooth"
  elif (."node.name" // "" | test("^alsa_(input|output)\\.platform-sound\\.")) then "handset"
  elif . == null then "unresolved"
  else "other" end;
def interface:
  if ((."application.process.host" // "" | ascii_downcase) == "waydroid") and
      (."media.name" == "ALSA Playback" or ."media.name" == "ALSA Capture") then "waydroid"
  elif ."media.name" == "ALSA Playback" or ."media.name" == "ALSA Capture"
      or (."application.name" // "" | startswith("ALSA plug-in")) then "alsa"
  elif (."application.process.binary" // ""|test("^android\\.hardware\\.audio|^audioserver$")) then "android"
  else "other" end;
def direct:
  ([node | {key:(.id|tostring),value:.info.props}] | from_entries) as $n |
  [.[] | select(.type=="PipeWire:Interface:Link" and .info.state=="active") |
    $n[.info["output-node-id"]|tostring] as $out |
    $n[.info["input-node-id"]|tostring] as $in |
    if ($in | capture) then
      "capture/" + ($in|interface) + "/" + ($out|endpoint)
    elif $out."media.class"=="Stream/Output/Audio" then
      "playback/" + ($out|interface) + "/" + ($in|endpoint)
    else empty end] | unique;

def nodes: node | .info.props;
def devices: .[] | select(.type == "PipeWire:Interface:Device") | .info;
def classify:
  if type != "string" then "unknown"
  elif startswith("a2dp-") then "a2dp"
  elif startswith("headset-head-unit") or startswith("handsfree-head-unit") then "headset"
  elif . == "off" then "off"
  else "other" end;
{
  defaults: ([.[] | select(.type=="PipeWire:Interface:Metadata" and .props."metadata.name"=="default") | .metadata[]? |
              select(.subject==0 and (.key=="default.audio.source" or .key=="default.audio.sink")) |
              (if .key=="default.audio.source" then "in/" else "out/" end) +
              (if (((try .value.name) // "")|startswith("bluez_")) then "bluetooth"
               elif (((try .value.name) // "")|test("^alsa_(input|output)\\.platform-sound\\.")) then "handset"
               else "other" end)]|sort),
  direct: direct,
  profiles: ([devices | select(.props["device.api"] == "bluez5") |
              (.params.Profile[0].name // null) | classify] | sort),
  handset: ([devices | select(.props["device.name"] == "alsa_card.platform-sound") |
             .params.Route[]? | select(.direction == "Output") |
             if .name == "[Out] Earpiece" then "earpiece"
             elif .name == "[Out] Speaker" or .name == "[Out] Speaker2" then "speaker"
             else "other" end] | sort),
  capture: ([nodes | select(capture)] | length),
  bt_playback: ([nodes | select(."media.class" == "Audio/Sink" and
                                ((."node.name" // "") | startswith("bluez_output.")))] | length),
  bt_microphone: ([nodes | select((."media.class" == "Audio/Source" or ."media.class" == "Audio/Source/Internal") and
                                  (loopback | not) and
                                  ((."node.name" // "") | startswith("bluez_input.")))] | length)
}
