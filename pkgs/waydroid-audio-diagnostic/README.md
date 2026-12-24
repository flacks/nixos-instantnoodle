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
