# Blank NFC-A tag check on OxygenOS

This temporary foreground reader checks discovery and loss of a connection
on an unlocked stock phone. It has no launcher entry. Use a new, empty
NTAG 213 test tag or its emulation, away from any other tags or cards.
Leave NFC settings as found. Skip the test if NFC is off.

The app requests only NFC permission. Android performs normal NFC-A
discovery. The app skips NDEF checking, opens an NFC-A connection and
samples its [known connection state](https://developer.android.com/reference/android/nfc/tech/TagTechnology#isConnected())
every 100 ms. It never requests a tag identifier, reads a message or
sends an application command to the tag. Its private event file contains
elapsed milliseconds since boot, event type and two counts. No network
access is needed.

## Build and test locally

Use a JDK with Java 11 release support, zip, and an Android SDK with
platform 36 and build tools 35.0.0. Set `ANDROID_SDK_ROOT` to its absolute
path. Run from this directory. The script runs session tests, builds and
signs a debug APK, checks permissions and discards the temporary signing
key. It refuses to overwrite an existing APK.

```sh
work=$(mktemp -d)
bash build.sh "$work/reader.apk"
```

To run only the event tests without an Android SDK, use an empty output
directory and a JDK.

```sh
classes=$(mktemp -d)
javac --release 11 -d "$classes" Session.java Test.java
java -cp "$classes" org.mobilenixos.instantnoodle.blanktag.Test
```

## Run manually

Use an authorized ADB connection to the intended stock device with the
owner active as user 0. Set `ANDROID_SERIAL` to select it explicitly.
Check for any existing installation or retained package data first.

```sh
pkg=org.mobilenixos.instantnoodle.blanktag
adb shell am get-current-user
adb shell pm list packages -u "$pkg"
```

Stop if the package appears, the user differs or either check fails.
Install the new build once. Only a caller with the system DUMP permission,
such as the ADB shell on the test build, can start the activity.

```sh
adb install --no-streaming --user 0 "$work/reader.apk"
adb shell am start --user 0 -n "$pkg/.Reader"
```

1. Wait for **Ready** with both counts at zero.
2. Hold the blank tag still near the upper back of the phone for about
   three seconds. Confirm **Tag detected**. Move the tag at least 30 cm
   away and check that **Tag removed** appears only then.
3. Leave the tag away, lock for ten seconds, unlock and wait for **Ready**.
   Repeat once. Expect two detections and two removals in total.
4. Stop emulation and move the tag away before leaving the reader.
   Ordinary Android tag handling can resume when the reader stops.

The detection count advances on discovery. The removal count requires an
established link that Android subsequently reports lost at least 500 ms
after connection. Only the operator can confirm physical removal. Treat
an early loss, error, unexpected count, duplicate, interrupted presentation
or timeout as inconclusive. Each foreground check expires after four
minutes and each presentation after 30 seconds. Leaving the activity
disables reader mode. Returning starts a new check within the same activity.

Read the optional event file before cleanup. Use the following cleanup
only for the temporary package just installed on this same device.
Uninstall even after an inconclusive check and confirm the last command
returns no package.

```sh
adb exec-out run-as "$pkg" cat files/events
adb uninstall "$pkg"
adb shell pm list packages -u "$pkg"
```
