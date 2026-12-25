# Android communication audio on a Linux phone

This optional diagnostic samples the host Bluetooth link count, Android's
actual audio mode and the PipeWire graph. Use it to distinguish a profile
transition from a lost link. It makes no routing changes, opens no audio
devices and does not wake a frozen container. It logs fixed categories and
counts when state changes. Addresses, app names, titles and raw dumps never
go to the log. The observer is separate from the installed system.

Run `bash test.sh` to check the output filter, then `bash observe.sh 60` in a
terminal as the phone's desktop user. This assumes the operator can already
use noninteractive sudo for the two fixed LXC status commands. Missing
permissions produce an unknown mode. The default is 60 seconds, up to 120.
Times are wall-clock seconds relative to the start. Samples begin at least
half a second apart. Probes are sequential. Do not infer exact ordering
within a sample or exclude shorter disconnects. Discard comparisons across
a clock change.

After sampling, the same command prints a second section of radio events
from the current boot within that time window. It uses the desktop user's
journal access. Only a timestamp and fixed event type leave the filter.
No controller dump is requested or read. A missing or incomplete journal
is flagged. Silence cannot rule out events that the system did not log.

Look for `dump-start` followed by `handsfree-disconnected` and `uart-ready`.
This sequence occurred during a reported car call. A lone UART setup can
also happen during normal power-on. Check when Bluetooth playback and
capture actually resume relative to setup. A missing media endpoint or
profile describes a problem restoring media. It cannot establish whether
the headset microphone was connected.

## Parked comparison

Use a single connected Bluetooth audio device with other accessories
disconnected. Start in A2DP, place an agreed test call, then hang up and
wait for media to return. Repeat on a headset before changing the car policy.

- A link count that falls to zero shows a host disconnect at sample time.
- With one link maintained, check how long it takes for a headset profile,
  running Bluetooth sink and running source to appear. A profile by itself
  does not establish that the other person can hear speech.
- A running capture stream may belong to another app. Compare with Android
  communication mode, check two-way speech manually and confirm mute and
  teardown separately. Use an idle phone without other recording apps.
- Handset reports the selected ALSA output, even while that output is idle.
  It cannot prove the audio destination of a particular app.

The normal HiFi route currently offers speaker and internal microphone.
Cellular uses a separate Voice Call profile with earpiece controls and DSP
call levels. Test a dedicated communication route with independent levels
before advertising an earpiece to Android. Do not hand Android control of
the host Bluetooth radio or assume that a media profile has a microphone.

## Distinguishing routes and levels

`defaults` lists the current PipeWire choices for input and output. A stream
may follow a different device. `direct` follows active stream links to their
first peer. It reports only direction, a coarse stream type and endpoint
category. Multiple channels collapse to one path. An ALSA client using the
Pulse plugin is consistent with this Waydroid HAL, though Linux apps can
use it too. Neither class nor name authenticates a client. Filters and
loopbacks may hide the final hardware. A Bluetooth loopback is a potential
route, not evidence that the headset microphone is on. The capture count
excludes monitor and Bluetooth loopback streams. An open Sound settings
panel can keep a sink running even on an idle phone.

## Optional Android 12+ check

The separate `communication` test asks Android which devices it can offer
during communication mode. It never selects a route, opens a stream or
places a call. The XML grants only MODIFY_AUDIO_SETTINGS. The DUMP
permission on the activity restricts launching it to privileged test tools.
Use an idle test session. Audio mode can affect other apps temporarily.

Use a JDK, Android SDK platform 35 or newer, build-tools 35 and zip. The
script signs an ephemeral APK and checks its permission list. Supply
absolute paths for the SDK jar and a new output file.

```sh
bash communication/build.sh "$ANDROID_HOME/platforms/android-36/android.jar" /tmp/route-test.apk
```

Check first that the package is absent for all users. Install the APK on
the test guest only. From its privileged Android shell, start the activity
while the display is awake. Read only the probe's log tag from that run.

```sh
am start -W -n org.example.oneplus.communication/.Probe
sleep 5
logcat -d -b main -v raw -s Op8RouteProbe:I
```

Expect a baseline, two samples and a release. Check that mode returns to
normal. Repeat with the headset selected on Linux, then uninstall only the
test package. Compare the Android choices with the host observer. Android
may revert a request from an app with no active streams. Only count samples
where the reported mode is 3. Test two-way audio separately with a willing
caller. A silent mode request cannot test microphone-triggered switching.

## Short route changes

Run `bash links.sh 60` alongside the sampled observer when checking a
profile change. It follows [PipeWire graph updates](https://github.com/pipewire/pipewire/blob/1.6.12/doc/dox/programs/pw-dump.1.md)
for up to 120 seconds. Each line reports the time since this monitor
started and the current set of active direct routes for guest ALSA streams.
The input stays in a pipe. Only fixed categories and elapsed times are
printed. Use the phone's desktop session. No microphone access is needed.

- `playback/speaker` means a direct link to the OnePlus HiFi speaker.
  A link alone cannot establish what someone heard.
- `capture/bt-loopback` identifies the virtual input. Confirm the physical
  headset source separately using the sampled observer.
- `unresolved` means an endpoint has not appeared yet. An empty array
  means no matching active direct link is visible at that point.

Stream labels can cover multiple Android apps. Channel duplicates
collapse into one entry. Timestamps reflect receipt of a batch. Several
events may be batched together. Raw events are never written to disk.
Treat a failed monitor, a clock change or a missing initial playback
route as an incomplete comparison. Run `bash test.sh` to replay synthetic
updates including an ID reused after device removal.
