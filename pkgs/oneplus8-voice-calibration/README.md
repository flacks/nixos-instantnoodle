# OnePlus 8 voice helper modules

`default.nix` builds the mailbox, receive/transmit topology registration and
calibration provider together against the exact voice kernel. The provider
includes the accepted stereo conversion, receive gain, mute interactions and
reusable-session fixes.

Receive volume at 0% uses the stock CVP receive-device mute command; the lowest
calibrated gain alone remains audible. Positive volume restores calibrated gain
before unmuting. Gain and mute acknowledgments are cached separately and reset
for each session, so redundant ALSA writes are coalesced without hiding the
0% to 1% transition. Receive mute does not alter the CVS microphone mute.
`volume-test.py` checks the actual control and wire format, command failures,
reset handling and the gain-before-unmute ordering.

From a consuming flake with `lib.mkPhone` or a matching voice-trial
configuration, build the modules for the target kernel. Replace `phone` with
your exported configuration name if needed:

```sh
PHONE_CONFIG=phone
nix build --impure ".#nixosConfigurations.${PHONE_CONFIG}.config.system.build.oneplus8VoiceModules" \
  --no-link --max-jobs 0 --builders @/etc/nix/machines --option extra-platforms i686-linux
```

Verify that the selected kernel derivation uses persistent ccache. No module is automatically
loaded by this artifact. In particular, the mailbox's published DMA remains
pinned until reboot and becomes unusable after an ADSP reset.

The mailbox normally permits only one publication per boot. Its read-only,
default-off `recover=1` module parameter permits re-publication when the MHI voice
child returns on the original registered PCI device. It requires an acknowledged
previous publication, unchanged strict DMA domains and every original mapping.
ADSP shutdown, original PCI removal or an unacknowledged publication permanently
prevents recovery. A failed identity or mapping check rejects that probe; a later
probe must pass every check again. Re-publication retains the original
pages, both mappings and the single module pin; it never clears or remaps them.
This is a source-tested prerequisite for retained-controller recovery, not proof
that a failed PCIe link can recover. No phone configuration enables this option.

`mailbox-test.py` compiles the complete mailbox C source with synthetic kernel,
DMA and firmware peers. The package runs it before Kbuild; for a local sanitized
check, run from this directory:

```sh
python3 -B mailbox-test.py --source mailbox.c --sanitize
```

The fixture checks repeated recovery, default refusal, mapping identity, vote and
publication failures, and reset/removal at the acknowledgment boundary without
hardware access.

The kernel preserves its actual full-build `Module.symvers`. Each helper uses
that table with `modules_prepare`; it does not rebuild vmlinux or substitute
made-up exports. Kbuild checks imports against the final kernel. The helper
package records the kernel path and exact configuration beside its modules.

## Supply the factory tables

The package expects a fixed-output archive of three factory-derived table
headers, in stream/device/processor order. Build it on a workstation from
the supported stock ODM image with `oneplus8-owner-tools`. Set `ODM_IMAGE`
to the image path and `CALIBRATION_DIR` to a new private output directory.

```sh
nix run .#oneplus8-owner-tools -- export-voice-calibration \
  --odm-image "$ODM_IMAGE" --output "$CALIBRATION_DIR"
nix-store --add-fixed sha256 "$CALIBRATION_DIR/oneplus8-voice-calibration-v2.tar.xz"
```

For a newly exported v2 archive, set
`mobile.oneplus8.voiceRuntime.calibrationArchiveVersion = 2;` in the consuming
configuration. Installations using the original v1 archive retain the default
version 1. Nix verifies the corresponding archive digest. The archive and
compiled tables enter the build store. Provision the four AudioPD firmware
files separately on the phone.

Use `acquire-android-images` first for the qualified embedded snapshot layout;
the owner-tools README documents its supported source versions and complete
image/digest pins. Export reads only the two fixed Global/Speaker ACDB files,
validates every generated header and archive, and refuses an existing output.
Its archive matches the existing `requireFile` identity byte-for-byte. The
workstation package contains serializers and manifests, with no proprietary
payloads or additions to the phone profile. Preserve the output privately.
Qualification of other factory versions and each handset's separate private
calibration remain open; arbitrary calibration substitution is unsupported.

## Calibration reuse

`reuse-after-release.patch` removes the diagnostic's eight-call limit.
Active-session and processor-reset guards remain unchanged. A failed
registration, deregistration or DMA unmap acknowledgment still pins the
mapping and prevents reuse. Successful release permits another session.

The lifetime test consumes the reconstructed final provider and private
factory table headers. It exercises actual provider C with synthetic
DMA/APR, including every command failure/reset, allocation and mapping
failures, 100 sessions for each of four calibration configurations, and
informational counter rollover. Stereo conversion and receive-gain wire
helpers have separate tests; this fixture supplies their success boundary.

Run against the exact built provider source, not a partially applied patch:

```sh
python3 -B lifetime-test.py --source /path/to/provider.c --data /path/to/private-tables
```

The provider still requires the individually qualified current kernel,
firmware registrations and private factory calibration. Boot activation and
remote-reset recovery remain separate from a successful module build.
