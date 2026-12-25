# Waydroid call routing experiment

While testing a Signal call on an Android 13 guest, the Android device list
contained only Speaker. Linux sent the audio to an A2DP headset and used
the phone microphone. Moving the guest playback and capture streams
individually allowed speaker playback and hands-free operation. During the
return to A2DP a sample showed a brief link to the handset speaker. The
duration and audibility are unknown.

This optional WirePlumber 0.5 hook keeps a selected Bluetooth output on the
same accessory as its sink disappears and reappears during profile changes.
No phone configuration loads it. Run `bash test.sh` with WirePlumber
0.5.21, PipeWire 1.6.12, dbus-run-session, jq and coreutils. It uses an
isolated policy daemon, silent playback and synthetic sources only.

## Contract for the future host control

The client supplies a per-node string on default metadata under
`waydroid.call.route`. The value is
`stream-object-serial:kind:initial-target-object-serial`. The subject is
the stream's live node ID. Only a matching guest ALSA stream can participate.
The keys are independent of WirePlumber's saved stream targets. Nothing
sets a global default. Valid kinds are

- `bluetooth` for a selected BlueZ playback sink. Preserve its BlueZ device
  identity in memory as sink serials change.
- `speaker` for the OnePlus HiFi speaker, only after explicit selection.
- `headset` for the matching BlueZ microphone loopback. Normal WirePlumber
  policy handles the hands-free profile switch.

Set and verify the output selection before requesting the microphone.
Clear the microphone request first. Wait for stereo playback to settle or
the call stream to end before releasing the output guard. Clearing a key
restores ordinary routing, including normal fallback. The hook does not
create an earpiece path. That needs separate gain and amplifier qualification.

The test monitors link additions through a simulated stereo to hands-free
round trip. The selected microphone disappears and returns while another
accessory is available. The test rejects even temporary links from the
protected streams to other devices. It also checks ambiguous replacements,
wrong stream serials, release, an unrelated app and a new guest stream
after teardown.

Metadata and session flags end with the stream. The caller still needs to
detect call boundaries and revalidate nodes after restarts. Waydroid can
share streams between apps, so host labels cannot identify an individual
Android caller. Use this only as routing policy. It does not prevent
controller resets, and unguarded new streams follow normal policy.
