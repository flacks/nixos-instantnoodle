# Experimental modem call PCM endpoint

This package connects the generic QDSP6 host-PCM owner to one duplex ALSA
device. It is opt-in development code, absent from either phone's normal
configuration. The `chimera-host-pcm-trial` and `crystal-host-pcm-trial` flake
outputs select the complete kernel patch stack and shared qualification module.
Local AirPods playback and microphone levels have passed;
Bluetooth modem speech has not.

The kernel must include Mobile NixOS patches 0090–0094. The module defaults to
disabled and accepts `arm=1` only on `oneplus,instantnoodle`. Its initial
hardware qualification uses the existing Q6ASM DMA device with IOMMU SID
`0x1801` and address tag bit 32. Live duplex pacing and acknowledged stop/unmap
passed on Crystal; these assumptions are not a portable device-tree binding.

The factory RX/TX chains contain no device host-PCM modules. This package
registers separate IDs `0x1f825001` and `0x1f825002`, preserving factory module
order and appending the corresponding device tap. The loader checks q6core and
both leaf identities and requires successful registration before runtime uses
those IDs. It does not overwrite factory definitions or map DMA for registration.
Neither this helper nor its topology IDs enters ordinary phone configurations.

The card is `Q6Voice`, PCM 0: mono S16LE at 16 kHz, with 320-frame / 20 ms
periods and two to sixteen periods per buffer. Capture receives the modem's RX
tap; playback supplies its TX tap. ALSA rings use managed vmalloc memory and
remain separate from the qualified DSP DMA pages. The endpoint creates no DSP
mapping until an active call's PCM is prepared.

The voice core lends the MVM/CVP sessions after MVM starts. It drains the
client before stopping MVM or releasing calibration and sessions, including a
failed start that returned a cookie. An absent client preserves ordinary
internal call audio. Failed release pins the client module and all borrowed
sessions rather than freeing uncertain DSP-visible resources.

The endpoint uses the ALSA stream lock before its buffer lock. `trigger` and
`pointer` never sleep. `prepare`, `sync_stop`, close and call disconnect
serialize owner lifetime with a separate mutex. Close and managed-buffer
release occur after owner callbacks drain. Stopping either stream quiesces the
duplex owner and stops its peer, so a future PipeWire policy must manage both
streams together.

Playback keeps queued and completed positions separate. Filling a DSP frame
does not advance the ALSA hardware pointer; only its valid DSP return reports
progress. A short final drain tail fills the remaining frame with silence and
finishes after that return, so immediate close cannot cancel its submission.

A delayed watcher runs every 20 ms only while an owner is available. An owner
fault stops both ALSA streams with XRUN, waking their clients before attempting
DSP stop/unmap. It shares the owner mutex with prepare/close/disconnect. A
failed teardown retains the owner and session pointers, detaches callbacks and
refuses new preparation. Stream recovery cannot authorize freeing memory after
a DSP reset.

Run the focused test with patched kernel headers:

```sh
python3 -B pkgs/oneplus8-voice-pcm/alsa-test.py \
  --headers /path/to/patched/kernel/sound/soc/qcom/qdsp6
```

It compiles the actual endpoint C with synthetic ALSA/DSP boundaries and
ASan/UBSan. Nineteen scenarios cover ring copying, period/pointer updates,
partial playback drain, underrun/overrun, malformed frames, allocation/start
failures, fault-to-XRUN,
retained teardown, watcher cancellation and a real callback/close thread
interleaving. Platform discovery and module initialization are checked by
native Kbuild, not these mocks.

`integration-test.py` compiles the actual DMA owner and endpoint together,
reusing the boundary fixtures from the focused tests. It checks that the final
TX tail is submitted before any period is reported, and DSP consumption precedes
drain waking an immediate close. The close drains owner work before releasing
DMA pages. Mutation checks reject early completion, missing fault wakeup,
incorrect integer-constraint results and dropped drain tails.

The Nix package requires `ownerFixture` pointing to the pinned Mobile NixOS
`q6voice-pcm-test.py`. This is a build-time input; tests and kernel sources are
not installed on the phone.

The canary disables WirePlumber's automatic creation/probing of the Modem Voice
card. After native voice boot preparation, its loading service checks the boot,
kernel and all seven shared voice module identities before loading the exact
leaf endpoint with `arm=1`. Existing matching endpoints are left loaded; the
service never replaces or unloads shared modules. Nine loading tests cover
stale identity, another model, active calls and idempotent preparation. No DSP
PCM mapping is created merely by loading the card. Paired PipeWire streams and
real headset speech remain separate qualification steps.

Before enabling normal Bluetooth calls:

- Build the entire kernel and image; do not replace the shared APR/voice ABI
  modules live.
- Qualify DMA addressing, notification pacing, RX/TX tap semantics and reset
  handling on a real active call.
- Prevent WirePlumber from automatically probing this special-purpose card.
  Create paired PipeWire adapters only for an active call and selected headset.
- Verify microphone gain/mute, received-speech volume, headset disconnect
  fallback and consecutive calls. All audio stays in memory; durable records
  contain only aggregate states and timing.

## Build fixture source isolation

The owner integration fixture is copied into an individual Nix source input.
Changing unrelated files in the upstream Mobile NixOS checkout must not rebuild
this module or regenerate the call-audio qualification manifest. Changing the
fixture itself must still invalidate the build.

Run the source-context regression from this directory:

```sh
python3 fixture-source-test.py
```

It evaluates the actual package constructor against three synthetic upstream
sources. It does not compile ARM code or realize any derivation. The regular
module build still runs its existing owner/ALSA integration and loader checks.
