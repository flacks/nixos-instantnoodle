# Only return fixed categories. Never export device or process identifiers.
def nodes: .[] | select(.type == "PipeWire:Interface:Node" and .info.state == "running") | .info.props;
def devices: .[] | select(.type == "PipeWire:Interface:Device") | .info;
def classify:
  if type != "string" then "unknown"
  elif startswith("a2dp-") then "a2dp"
  elif startswith("headset-head-unit") or startswith("handsfree-head-unit") then "headset"
  elif . == "off" then "off"
  else "other" end;
{
  profiles: ([devices | select(.props["device.api"] == "bluez5") |
              (.params.Profile[0].name // null) | classify] | sort),
  handset: ([devices | select(.props["device.name"] == "alsa_card.platform-sound") |
             .params.Route[]? | select(.direction == "Output") |
             if .name == "[Out] Earpiece" then "earpiece"
             elif .name == "[Out] Speaker" or .name == "[Out] Speaker2" then "speaker"
             else "other" end] | sort),
  capture: ([nodes | select(."media.class" == "Stream/Input/Audio")] | length),
  bt_playback: ([nodes | select(."media.class" == "Audio/Sink" and
                                ((."node.name" // "") | startswith("bluez_output.")))] | length),
  bt_microphone: ([nodes | select(."media.class" == "Audio/Source" and
                                  ((."node.name" // "") | startswith("bluez_input.")))] | length)
}
