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

## One-way battery check

This is a development test for the host-to-guest path. It uses an already
running Android 13 guest on arm64. A host operator selects one BlueZ object
locally. Only a single battery result crosses the boundary. There is no
resident listener, pairing prompt, scan, GATT request or app installation.

* `battery.py --read-selected` reads one BlueZ device object path from stdin
  and checks the current snapshot. The radio must be powered, the accessory
  paired, connected, unblocked and resolved, and its services must match.
  Accept the stock advertising family or the resolved
  [serial service UUID](https://github.com/flipperdevices/flipperzero-firmware/blob/dev/targets/f7/ble_glue/services/serial_service_uuid.inc).
  A generic battery service alone cannot match.
  The [BlueZ battery property](https://github.com/bluez/bluez/blob/master/doc/org.bluez.Battery.rst)
  may be absent or cached. Do not assume a reading is fresh.
* A percentage from 0 through 100 is sent as `BAT1 64` plus a
  newline. The unknown response is `BAT1 -` plus a newline. The Android
  reader rejects extra bytes, invalid ranges and noncanonical forms.
* `guest-battery.sh` requires an operator with existing noninteractive LXC
  access. Only use a local DEX built from this directory. It looks up the
  Android platform class path separately, then runs the one-shot reader as
  the Android shell UID in a temporary directory. It passes the reader
  bytes and frame through stdin, verifies the DEX digest and removes the
  temporary copy on normal exit. It never exports a device path or bus.

Run the offline tests with a JDK and Python with dbus-next. To test on a
development phone, compile the client using the Android SDK and transfer
only the resulting DEX and the probe scripts. Keep generated files outside
the repository.

```sh
python3 -B -m unittest
bash test-battery.sh
work=$(mktemp -d)
javac --release 11 -d "$work" BatteryCheck.java
d8 --min-api 33 --lib "$ANDROID_JAR" --output "$work" "$work/BatteryCheck.class"
```

On the phone with the files in a private directory, exercise the reader
with a fixture before using a device selected on Linux.

```sh
printf 'BAT1 64\n' | bash guest-battery.sh classes.dex
python3 -B battery.py --read-selected < "$LOCAL_SELECTION" | bash guest-battery.sh classes.dex
```

The companion app still has no Android scan or GATT endpoint. This probe
only verifies a limited transport for one explicitly selected property.
