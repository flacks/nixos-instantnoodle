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

Build the optional artifact from the shared phone configuration:

```sh
nix build .#nixosConfigurations.crystal-voice-trial.config.system.build.oneplus8VoiceModules \
  --no-link --max-jobs 0 --builders @/etc/nix/machines --option extra-platforms i686-linux
```

Use `chimera-voice-trial` for Chimera. Both use the same code, while their
kernel/device-tree identities remain distinct. Verify the selected derivation
uses persistent ccache before starting a build. No module is automatically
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

The private `oneplus8-voice-calibration-v1.tar.xz` input contains only the three
previously qualified factory-derived table headers, in stream/device/processor
order. Its SHA-256 is pinned by `requireFile`. Preserve it with the project
artifacts and import it once on the build controller:

```sh
nix-store --add-fixed sha256 oneplus8-voice-calibration-v1.tar.xz
```

This small input and its tables embedded in the resulting module enter the
private Nix build/store; they contain no subscriber identities or recordings.
They are not published in the source repository. The four separate AudioPD
firmware files still use their existing private on-device provisioning path.
The maintained workstation tools reproduce the accepted archive from the pinned
stock ODM image, without booting Android or reading per-handset EFS/NV:

```sh
nix run .#oneplus8-owner-tools -- export-voice-calibration \
  --odm-image /private/android-images/odm.img \
  --output /private/voice-calibration
nix-store --add-fixed sha256 \
  /private/voice-calibration/oneplus8-voice-calibration-v1.tar.xz
```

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
