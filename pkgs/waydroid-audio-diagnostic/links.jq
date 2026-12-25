# pw-dump -mN gives one initial array followed by incremental arrays.
# Keep only fixed categories and live link endpoints in memory.
def category:
  (."node.name" // "") as $name |
  if ((."application.process.host" // "" | ascii_downcase) == "waydroid") and
     ."media.class" == "Stream/Output/Audio" and ."media.name" == "ALSA Playback"
    then "playback"
  elif ((."application.process.host" // "" | ascii_downcase) == "waydroid") and
       ."media.class" == "Stream/Input/Audio" and ."media.name" == "ALSA Capture" and
       (."stream.monitor" | tostring) != "true" then "capture"
  elif (."bluez5.loopback" | tostring) == "true" then "bt-loopback"
  elif ($name | test("^bluez_(input|output)\\.")) then "bluetooth"
  elif $name == "alsa_output.platform-sound.HiFi__Speaker__sink" then "speaker"
  elif ($name | test("^alsa_(input|output)\\.platform-sound\\.")) then "handset"
  else "other" end;

def update($event):
  ($event.id | tostring) as $id |
  if $event.type == "PipeWire:Interface:Node" then
    .nodes[$id] = ($event.info.props | category)
  elif $event.type == "PipeWire:Interface:Link" then
    if $event.info.state == "active" then
      .links[$id] = ($event.info | [."output-node-id", ."input-node-id"] | map(tostring))
    else del(.links[$id]) end
  elif $event.type == null and $event.info == null then
    # The server can retire a node before announcing its link removals.
    if .nodes[$id] then .links |= with_entries(select(.value | index($id) == null)) end |
    del(.nodes[$id], .links[$id])
  else . end;

def paths:
  .nodes as $n |
  [.links[] | . as [$src,$dst] |
    if $n[$src] == "playback" then "playback/" + ($n[$dst] // "unresolved")
    elif $n[$dst] == "capture" then "capture/" + ($n[$src] // "unresolved")
    else empty end] | unique;

foreach inputs as $batch ({nodes:{},links:{}};
  reduce $batch[] as $event (.; update($event)) |
  .previous = .current | .current = paths;
  select(.previous != .current) | .current)
