# Metadata comes from the journal. Never interpolate message or device strings.
def event:
  .MESSAGE as $m |
  if ._TRANSPORT == "kernel" then
    if ($m | startswith("Bluetooth: hci0: QCA collecting dump")) then "dump-start"
    elif ($m | startswith("Bluetooth: hci0: QCA setup on UART is completed")) then "uart-ready"
    elif ($m | startswith("Bluetooth: hci0: Frame reassembly failed")) then "frame-error"
    elif ($m | startswith("Bluetooth: hci0:") and test("timeout|timed out";"i")) then "controller-timeout"
    else empty end
  elif ._SYSTEMD_UNIT == "bluetooth.service" then
    if ($m | contains("ext_io_disconnected()") and test("hands-free";"i")) then "handsfree-disconnected"
    elif ($m | contains("a2dp.c:load_remote_sep()") and contains("not found")) then "media-endpoint-missing"
    elif ($m | contains("avdtp.c:cancel_request()") and contains("timed out")) then "avdtp-timeout"
    else empty end
  elif ._SYSTEMD_USER_UNIT == "wireplumber.service" then
    if ($m | contains("Could not find valid non-headset profile")) then "media-profile-missing"
    elif ($m | contains("Could not find valid headset profile")) then "headset-profile-missing"
    else empty end
  else empty end;

objects | select(.MESSAGE | type == "string") |
(.__REALTIME_TIMESTAMP | strings | select(test("^[0-9]{1,17}$")) | tonumber) as $t |
event as $name |
"\(($t - ($ARGS.named.origin // 0)) / 1000000) radio=\($name)"
