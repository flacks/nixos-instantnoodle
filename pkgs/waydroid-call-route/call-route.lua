-- Experimental per-stream route, intentionally outside stream restore.
-- The controller sends a live stream serial, route and target serial.
-- Never use global defaults to implement a private call route.
local common = require ("common-utils")
local linking = require ("linking-utils")
local key = "waydroid.call.route"
local ack = "waydroid.call.accepted"
local unresolved = "waydroid.call.unresolved"

local function endpoint (item, kind)
  if item == nil then return nil end
  local node = item:get_associated_proxy ("node")
  if not node then return nil end
  local p = node.properties
  if kind == "speaker" then
    if p["node.name"] == "alsa_output.platform-sound.HiFi__Speaker__sink" then
      return "speaker"
    end
  elseif kind == "phone" then
    if p["node.name"] == "alsa_input.platform-sound.HiFi__Mic1__source" then
      return "phone"
    end
  elseif kind == "bluetooth" and (p["node.name"] or ""):match ("^bluez_output%.") then
    return p["api.bluez5.address"]
  elseif kind == "headset" and (p["node.name"] or ""):match ("^bluez_input%.")
      and common.parseBool (p["bluez5.loopback"]) then
    return p["node.name"]
  end
end

SimpleEventHook {
  name = "linking/waydroid-call-route",
  after = "linking/get-filter-from-target",
  before = "linking/prepare-link",
  interests = {
    EventInterest { Constraint { "event.type", "=", "select-target" } },
  },
  execute = function (event)
    local _, om, stream, props, flags, selected = linking:unwrap_select_target_event (event)
    local node = stream:get_associated_proxy ("node")
    if not node then return end
    local p = node.properties
    if (p["application.process.host"] or ""):lower () ~= "waydroid" then return end
    local playback = p["media.class"] == "Stream/Output/Audio" and p["media.name"] == "ALSA Playback"
    local capture = p["media.class"] == "Stream/Input/Audio" and p["media.name"] == "ALSA Capture"
    if not playback and not capture then return end
    local md = common.get_default_metadata_object ()
    if not md then return end
    local request = md:find (props["node.id"], key)
    local route = flags.waydroid_route
    if not request or not route or route.request ~= request then
      for _, reply in ipairs ({ ack, unresolved }) do
        if md:find (props["node.id"], reply) then
          md:set (props["node.id"], reply, nil, nil)
        end
      end
      flags.waydroid_route = nil
      route = nil
    end
    if not request then return end

    local serial, kind, target_serial = request:match ("^(%d+):(%a+):(%d+)$")
    if serial ~= p["object.serial"] then return end
    if not ((playback and (kind == "bluetooth" or kind == "speaker")) or
            (capture and (kind == "headset" or kind == "phone"))) then return end

    -- Remember the endpoint only for the lifetime of the session item. The
    -- A2DP and hands-free sinks of the same headset have different serials.
    if not route then
      local initial = om:lookup {
        type = "SiLinkable",
        Constraint { "object.serial", "=", target_serial, type = "pw-global" },
      }
      route = { request = request, identity = endpoint (initial, kind) }
      flags.waydroid_route = route
      -- A serial lost before lookup has no identity to follow. Keep this
      -- stream unlinked until a fresh selection and let the picker retry.
      local reply = route.identity and ack or unresolved
      md:set (props["node.id"], reply, "Spa:String", request)
    end
    local target
    if route.identity then
      for item in om:iterate {
        type = "SiLinkable",
        Constraint { "item.node.type", "=", "device" },
        Constraint { "item.node.direction", "=", common.getTargetDirection (props) },
        Constraint { "media.type", "=", "Audio" },
      } do
        if endpoint (item, kind) == route.identity and linking.canLink (props, item) and
            linking.haveAvailableRoutes (item.properties) then
          local ok, passthrough = linking.checkPassthroughCompatibility (stream, item)
          if ok then
            if target then
              target = nil
              break
            end
            flags.can_passthrough = passthrough
            target = item
          end
        end
      end
    end
    -- Let prepare-link remove any old link and wait unlinked when absent.
    -- Do not fall through to a different device during profile replacement.
    if selected ~= target then event:set_data ("target", target) end
  end,
}:register ()

SimpleEventHook {
  name = "linking/waydroid-call-route-changed",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "metadata-changed" },
      Constraint { "metadata.name", "=", "default" },
      Constraint { "event.subject.key", "=", key },
    },
  },
  execute = function (event)
    event:get_source ():call ("schedule-rescan", "linking")
  end,
}:register ()
