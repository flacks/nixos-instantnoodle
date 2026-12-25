# Waydroid Bluetooth LE investigation

The first step is a manually requested, filtered BlueZ discovery check on
the Linux phone. Run with Python 3.11+ and dbus-next. The offline tests
do not use a radio.

```sh
python3 -B -m unittest
python3 -B discovery.py --discover
```

Use one powered adapter and close other discovery sessions first. The
client requests ten seconds of LE discovery. It checks the current BlueZ
objects against the [stock service UUID family](https://github.com/flipperdevices/flipperzero-firmware/blob/dev/targets/f7/ble_glue/profiles/serial_profile.c).
It reports a single category. It never pairs, connects, reads characteristics
or exports the host device list. BlueZ itself may cache discoveries.

A candidate is a single disconnected matching object on this adapter with
RSSI during discovery and no RSSI at baseline. Cached UUIDs, foreign
adapters, missing signal readings and ambiguous matches cannot select a
device. A negative result is inconclusive. A candidate is never proof of
identity or a grant to interact with a device. See the BlueZ
[discovery session rules](https://bluez.readthedocs.io/en/latest/adapter-api/)
and [device properties](https://bluez.readthedocs.io/en/latest/device-api/).

## Integration boundary

On the tested Android 13 images the framework has a Bluetooth manager but
reports Bluetooth disabled, no LE feature, and no Bluetooth HAL executable
in the vendor service directory. The unmodified Android app cannot use a
Linux discovery result directly.

Keep the physical controller, existing pairings, headsets and pairing prompts
with BlueZ. An Android implementation needs a scan and GATT client interface
to a host service. Scope each session to an explicitly chosen accessory and
app, check Android permissions, and drop the session on revocation, service
restart or radio loss. Never expose the system bus or the full pairing list
to the guest. A test app could exercise the host protocol first. Supporting
the unmodified app also requires Android framework integration, as discussed
in [Waydroid issue 155](https://github.com/waydroid/waydroid/issues/155).
