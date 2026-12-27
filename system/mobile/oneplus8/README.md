# OnePlus 8 builds and boot installation

Import this module through `lib.mkBase` for Phosh and the device hardware.
Use `lib.mkPhone` to compose the camera, fingerprint, native voice and modem
stack for an already provisioned device. Keep device identity, root backing
UUID, login credentials and per-unit calibration in your consuming flake.
See the [configuration example](../../../README.md#compose-a-configuration).

Hardware results below distinguish two OnePlus 8 test handsets as unit A and unit B.

The optional daily applications include Calls and Chatty (shown as Chats)
for ordinary calling and SMS qualification. Installing these interfaces does
not establish carrier voice, IMS, RCS or emergency-call support. SMS test
destinations are entered on the phone; no public echo number is assumed.

Carrier and APN selection belong to GNOME Mobile Network settings and
NetworkManager's persistent profiles. Normal and diagnostic phone configurations
do not install a carrier preset. A system switch must not re-enable a profile
that the user disabled or replace their selected APN. NetworkManager owns data
connection retries for enabled profiles; firmware startup recovery does not
select an alternative carrier/APN or override Cellular Off.

Unrelated package switches may restart Polkit to discover new application
policies. ModemManager wants and starts after Polkit, but does not require its
continued process lifetime: authorization still goes through the Polkit proxy,
while an authorization-daemon restart no longer tears down calls, IMS and data.
The prepared-modem prerequisite remains required. Actual modem/voice package
changes still need a quiescent update; this is not blanket restart suppression.

## Power profiles

The shared `mobile.oneplus8.powerProfiles` module supplies a narrowly scoped
OnePlus 8 backend for power-profiles-daemon and a Phosh **Power Mode** quick
setting. GNOME Power settings and `powerprofilesctl` use the same D-Bus owner;
the daemon persists the selected profile across restarts. Balanced is the
initial default, and an existing user selection takes precedence.

Power Saver keeps `schedutil` and limits each CPU cluster to an advertised
frequency at or below 65% of its maximum, and the GPU to an advertised frequency
at or below 70%. The current tables yield CPU ceilings of 1.1712, 1.4784 and
1.7472 GHz and a GPU ceiling of 400 MHz. The two percentages are typed Nix options.
Balanced restores full frequency ceilings with demand-based governors.
Performance uses the CPU performance governor at the normal hardware ceilings;
the GPU still scales on demand. Kernel thermal limits remain authoritative.

The backend checks the device compatible and frequency drivers before exposing
profiles, validates every planned write, respects existing frequency floors,
and rolls back a partially failed change. It does not change radio state,
charging thresholds, charging speed, display modes, app lifetimes or suspend.
The GNOME 80% charge-limit toggle is independent. Power Saver savings and
responsiveness still require workload and battery measurements; frequency caps
alone do not establish a particular runtime improvement or suspend readiness.

The shared NetworkManager patch derives an embedded Qualcomm modem's initial
EPS attach APN and authentication from the resolved, selected data connection.
This avoids retaining an Android carrier's attach APN after changing SIMs. It
does not write to the user's profile or choose a carrier. Explicit initial EPS
settings take precedence; an explicit empty attach APN keeps the operator's
default. Other modem plugins keep their existing behavior. Implicit attach
changes are deferred while voice calls exist, since changing attach can briefly
detach the radio. ModemManager skips updates when the settings already match.
The focused policy test runs against real libnm/libmm objects during each native
NetworkManager build.

Normal data deactivation disconnects only the completed connection's bearer,
preserving an unrelated IMS bearer owned by the IMS service. The bearer path
survives proxy cleanup and repeated disconnects, and is discarded before a new
connection attempt. Cancellation before a connection supplies a bearer retains
the existing abort-all behavior; full modem/radio disable is unchanged. An
actual-source deactivation test covers this ownership boundary. Incoming-call
wake still needs a separate hardware qualification with IMS retained.

When upgrading an older image, retire the obsolete generated Google Fi profile
without deleting user-created profiles. Preserve an actively used profile as a
normal persistent NetworkManager connection before retiring its generated copy.
Data readiness requires an actual cellular route and successful traffic, beyond
modem registration or a connected IMS bearer.

Chatty's upstream user service starts with the GNOME session and is available
through D-Bus activation. It handles `sms:` links. The optional libpurple/XMPP
backend is disabled to reduce the closure. Chatty currently requires libcmatrix
even for SMS, so the daily app profile permits only `olm-3.2.16`; no general
insecure-package allowance is enabled. This deprecated dependency serves Matrix,
not the ModemManager SMS backend. Matrix accounts remain unconfigured and their
encryption is not qualified by this SMS deployment.

Phosh serializes proximity-sensor claims and releases, reconciles delayed
replies with the latest call state, and removes its input-blocking overlay
immediately when a call ends. It follows the audio manager's default sink and
port, claiming proximity only for a known earpiece route. Speaker, headset,
missing and unknown routes keep the screen accessible, including during sensor
release or audio-server loss. Focused callback checks run during each native
Phosh build; real call behavior still needs qualification.

A physically detected eUICC can report no active primary GW session for over a
minute. The local ModemManager patch allows 45 readiness retries for a detected
SIM, with the existing two-second interval. Empty slots retain seven retries.
Initialization continues as soon as the card becomes ready; PIN/PUK checks and
final failure stay intact. A build check exercises the production budget selector
with present and absent SIM objects.

## Internal speaker startup

The HiFi speaker queues 480 extra frames in ALSA, one 10 ms hardware
period at 48 kHz. This targets short gaps after an idle start with
256-frame PipeWire cycles. It applies to every client of that speaker.
The earpiece, USB and Bluetooth sinks, capture and dedicated voice PCM
keep their own settings. The rule leaves stream volumes and graph
quantum alone.

On unit A with the display off, four cold starts of a four-second native
silent stream at 256 frames added 112, 68, 110 and 18 speaker errors to
PipeWire's counter with the original zero headroom. Two starts each at
480 and 960 frames added none. The smaller setting also gave zero errors
when starting Android notification and media tones.

With Android media at 15/15 and the speaker at 50%, resuming Spotify
from the lock screen stuttered with the default buffering. The speaker
reported 24 errors in the first 2.17 seconds and the Waydroid stream
reported 50. Repeating the same action from idle with 480 extra frames
sounded clear from the start and both counters stayed flat. The device
kept the same 256-frame cycle. The comparison used a live parameter
override, removed after the test.

Spotify paused on headset loss and sounded clear when manually resumed.
Continuous music through a disconnect remains unverified.

Run `python3 tests/speaker-config-eval.py --flake <operator-flake> <phone> ...`
from this directory to check the scope of the rule. After switching to
the build, use `wpctl inspect` to identify the HiFi speaker, then check
`api.alsa.headroom` in `pw-cli enum-params <speaker-id> Props`. Compare
cold starts with the PCM closed before each run. An open output meter
can keep the speaker awake and hide a startup failure.

With the rule installed, both handsets played Spotify clearly after a
lock-screen resume. The first handset also passed a four-second Android
notification test with the display off and the speaker idle. The app sent 192,000
frames with no AudioTrack underruns or added PipeWire errors on
the speaker or Waydroid stream.

## Android media on Phosh

With `mobile.androidApps.mediaControls` enabled, the Waydroid bridge
publishes the active MediaSession on the desktop user's bus as
`org.mpris.MediaPlayer2.waydroid`. Its album cover comes from an embedded
Android bitmap. The helper scales it to at most 160 pixels on the long
edge. A cover larger than 18,000 bytes after JPEG compression is omitted.
The helper never opens a URI supplied by an Android app. The publisher
keeps one private thumbnail under `$XDG_RUNTIME_DIR` and retires it when
the cover changes or the session ends.

Phosh's back 10 and forward 30 buttons use MPRIS `Seek`. They require
Android to advertise `ACTION_SEEK_TO` and supply a known position. The
bridge translates microseconds to milliseconds and waits up to a second
for Android to report the new position. Seeking before the beginning
returns to zero. Seeking beyond a known end requests Next where supported.
`SetPosition` ignores stale track IDs and out-of-range positions.

For a quick check, start a song, change albums and compare the artwork in
Quick Settings and on the lock screen. Pause away from either end and
try both jumps. Check that playback stays paused, then resume and try
again. This command checks seek support without printing track metadata.

```sh
busctl --user get-property org.mpris.MediaPlayer2.waydroid \
  /org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.Player CanSeek
```

If audio plays while controls are missing, check the app's own playback
progress and Android's default network. A CONNECTING session with no
Play action can leave the Phosh widget hidden. On the test handset a
framework restart left Android without a default route even while the host
retained Wi-Fi. Restarting Waydroid restored the route and the session
controls. Doing so closes Android apps.

## Native voice audio

The full `lib.mkPhone` configuration includes the Q6 MVM/CVS/CVP services, hostless `VoiceMMode1` PCM, IMS
service and continuous call-audio runtime. Voice is enabled before the captured
kernel wrappers are constructed. Preparation validates the matching kernel,
firmware interfaces and AudioPD instance at each boot before starting audio.
The drivers still require upstream review and further reset qualification.
Carrier activation, subscription entitlements and emergency calling remain
separate requirements.

For isolated voice diagnostics, `lib.mkOnePlus8VoiceTrial` constructs the
voice kernel without the automatic voice/IMS startup of the full phone stack.

Ordinary phone outputs include the qualified modem PCM card, privileged route
executor and PipeWire call selector, including Bluetooth headset routing. For direct PCM diagnostics, the voice trial constructor accepts `hostPCM = true`
without adding the full profile's route executor. The loading
service checks the matching boot and all shared voice module identities, and
WirePlumber automatic probing is disabled for this call-only card. Shared voice
ABI changes require a complete matching kernel and reboot; do not replace those
modules live.

ModemManager also wants IMS, the voice runtime and route executor. A later provider
start therefore reacquires consumers that failed before initial preparation,
while existing PartOf/BindsTo and ordering keep teardown tied to the provider.
IMS keeps its graceful bearer cleanup and does not restart blindly after a crash.
Preparation still rejects an invalidated mailbox, changed AudioPD owner or
unqualified DMA state. This does not authorize republishing an existing mailbox
following a live modem reset.

The voice kernel incorporates the same privileged, endpoint-scoped QRTR
announcements and service-addressed delivery used by the working voice relay.
It preserves the real full-build symbol table for the optional
`system.build.oneplus8VoiceModules` mailbox/topology/calibration package.
This consolidates the earlier manually combined driver packages. Ordinary
outputs include the matching provider and automatically qualify voice startup.
See `pkgs/oneplus8-voice-calibration` for the private calibration input.

The development-only `pkgs/q6voice-smoke` client opens both halves of an explicit
`hw:CARD,DEVICE` PCM for three seconds and closes them. It does not read or write
audio samples. Identify the voice PCM and configure its routes before running
it. DSP initialization success alone does not establish working call audio.

The kernel path test covers initialization failures, repeated open/close cycles
and mixer-route ownership with mocked DSP commands. New driver objects also
compile with warnings treated as errors before the full native kernel build.

The qualified diagnostic route supports two-way loudspeaker speech, transmitted
microphone gain and DSP microphone mute on unit B. `TX_DEC0 Volume` controls
microphone gain; `VoiceMMode1 Capture Switch` controls transmitted-speech mute.
`VoiceMMode1 Playback Volume` exposes calibrated receive attenuation, with zero
muting received speech independently of the microphone. The experimental Voice Call UCM profile exposes these controls through
PipeWire and callaudiod. Physical calls passed two-way speech, rocker volume,
microphone gain and mute. The original bounded recorder stopped all helpers,
explaining silence on later calls. A continuous qualified-boot service now
keeps audio support available independently of recorders. Automatic boot
preparation has passed on unit B; remote-processor recovery remains open.

The internal microphone defaults to 75% in the shared WirePlumber policy.
Saved user levels take precedence. Both HiFi and the experimental call
profile expose hardware gain, capped at raw 114 / +30 dB for recording and
raw 102 / +18 dB for calls. These ceilings are 6 dB below the previous range.
HiFi retains software mute; calls use the independent DSP capture switch.
The numbered microphone and call-speaker nodes are matched explicitly so
they negotiate the intended S16LE format. An earlier regular-expression
error allowed S24_LE capture and produced full-scale noise in a quiet room.

This uses a small downstream PipeWire UCM extension, `CaptureVolumeLimit`,
expressed in raw mixer steps and applied before ACP probes its dB range.
It reuses ACP's existing volume-limit validation and leaves the master mute
element independent. The extension still needs ALSA/PipeWire upstream review;
it is paired with both OnePlus 8 capture profiles. Other devices keep their
normal PipeWire package. Changing the gain ceiling requires checking actual
mixer values at several slider positions, saved-level restoration across
profile changes, and independent mute behavior.

The continuous runtime owns fixed DSP route selectors. UCM must not toggle
them: Calls and q6voiced process hangup independently, and a selector write
before PCM close returns EBUSY. The resulting UCM failure previously left
normal media unavailable after a successful call. Both startup and hangup
orderings now pass local hardware checks. See `pkgs/oneplus8-voice-runtime`.

Incoming-call publication can precede UCM route activation. The patched
q6voiced retries failed PCM setup at 100 ms intervals for up to ten seconds,
using a monotonic deadline and cancelling retries when the call ends. Partial
TX/RX handles close before another attempt. Tests cover delayed routes, busy
D-Bus traffic, failed preparation, retry exhaustion and hangup.

q6voiced now discovers existing ModemManager calls when it starts, after a
modem-service owner appears and after object publication. It handles the real
`CallDeleted` signal (oFono uses `CallRemoved`), and drains messages queued
during synchronous discovery before waiting for new traffic. A private D-Bus
test covers those boundaries using the real main loop and mocked ALSA hardware.

`mobile.oneplus8.audioPD.enable` adds the reproducible, separately opt-in
AudioPD firmware host. It requires the voice kernel and a provisioned private
firmware tree. With that configuration installed, provision the four qualified
factory files from a preserved tree once:

```sh
sudo oneplus8-provision-audio-pd --source /path/to/preserved/audio-pd/root
sudo systemctl start oneplus8-audio-pd
```

The provisioner refuses to replace existing state. It validates the accepted
factory checksums and publishes a private tree under `/var/lib/oneplus8-audio-pd`.
No firmware enters the Nix store and the runtime service mounts no Android
partition. Before every start, it checks the files, device family, ADSP state,
reserved heap and VMID configuration. The service follows the FastRPC device
lifetime and restarts on failure with a rate limit. Start, manual restart and
automatic recovery after a killed helper have passed on unit B with the real
audio protection domain reporting UP;
remote-processor recovery remains unqualified. Service
activation alone is not a readiness signal for the modem transport.

The generated unit is available as `system.build.oneplus8AudioPDService` for
isolated qualification. Ordinary phone outputs enable AudioPD through the
continuous voice runtime; diagnostic voice-trial outputs leave it disabled.
Its firmware and platform checks can be tested without private data or a phone:

```sh
python3 -B system/mobile/oneplus8/tests/audio-pd.py
```

The provider now permits repeated balanced sessions without an artificial
call-count limit, and q6voiced owns a renewable wake lease only during calls.
The mailbox still has a one-boot/reset-invalidated lifetime. Unit B's normal
boot is qualified; remote-reset recovery remains unfinished.
Android selects the upper amplifier (`TFA_CHIP_SELECTOR=1`) and its `receiver`
profile for earpiece calls. The voice kernel now exposes guarded TFA9874 controls:
UCM disables both amplifiers, applies the complete receiver recipe to the upper
one, and leaves the lower one disabled. Speaker and HiFi restore the qualified
Linux media recipe. Field writes require confirmed power-down; uncertain writes
require a complete recipe before enabling again. The desktop selects separate
earpiece and speaker call profiles through callaudiod. Unit B's physical
route switching and deliberate near/far proximity checks passed. An earlier
report of intermittent unexpected blanking remains unresolved.

ALSA's simple mixer writes both controls in the shared VoiceMMode1 element:
a capture-switch change first rewrites receive volume. The stock DSP rejects
an already-applied volume step with status 9, which prevents the microphone
switch write. The diagnostic calibration provider coalesces acknowledged
steps after checking session ownership and reset state, and invalidates its
cache for each new session. Preserve this behavior when packaging the provider;
nearby desktop percentages can also map to the same factory gain step.

Do not live-reload APR service drivers, including `q6cvs` and `q6cvp`. The current
APR bus removes their receive-routing entry on driver removal without restoring
it on reprobe. A bound driver can therefore time out on every DSP reply after
reload. Install those modules in the boot image and reboot until the APR
remove/probe lifecycle is repaired and qualified. Reloading only the voice core
and DAI has a separate, tested lifecycle and does not establish APR reload safety.

## Low-battery startup

The shared battery gate admits boot at 5% and at least 3.6 V. After a low or
unknown reading, both conditions must remain satisfied for ten seconds before
boot continues; it no longer waits for 10%. While waiting, the charging display
turns off after ten seconds and Power or either volume button wakes it briefly.
Both tested installations used this gate with `schedutil` during early charging
and normal operation.

These are startup policy limits, not a guarantee against voltage sag on an aged
battery. The policy and early-boot runtime tests cover the 5% boundary; a physical
boot at that charge level remains to be qualified. Charging and thermal limits
remain independent, as does the installer's 30% minimum for writing boot images.

## Build and deploy

Run the build from the consuming flake with your firmware configured. Use its
NixOS configuration name and the SSH destination for the provisioned handset.
The following example assumes the template's `phone` output, a native ARM builder
in `/etc/nix/machines` and a signing key whose public key the phone trusts.

```sh
PHONE_CONFIG=phone
SYSTEM=$(nix build --impure ".#nixosConfigurations.${PHONE_CONFIG}.config.system.build.toplevel" \
  --max-jobs 0 --builders @/etc/nix/machines \
  --option extra-platforms i686-linux --no-link --print-out-paths)
```

Before building a new kernel, check that its derivation selects the persistent
ccache wrapper. To deploy, set `SIGNING_KEY` to the signing key path on the
controller and `PHONE_SSH` to your SSH destination. With the phone's installer
enabled and boot state initialized, sign and install the next generation:

```sh
sudo nix store sign --recursive --key-file "$SIGNING_KEY" "$SYSTEM"
nixos-rebuild boot --store-path "$SYSTEM" --target-host "$PHONE_SSH" \
  --elevate sudo --no-reexec
```

`boot` installs the next boot without changing the running system. `switch` also
activates it; `test` activates without installing a boot image. Changing a kernel
still requires a reboot. Neither the installer nor `nixos-rebuild` reboots the
phone automatically. A phone-local rebuild can use the standard flake interface
once its build source, private inputs and remote builders are accessible there.

## One-time adoption

`mobile.oneplus8.bootloader.enable` enables the NixOS external bootloader hook.
Adoption assumes a working manual installation, a matching boot image, its
own private account and encrypted root, and a tested independent recovery path.
Preserve the existing boot records on managed phones. Never use adoption to
repair missing records on a managed installation.

For first adoption, leave both
`mobile.oneplus8.bootloader.generationMenu.enable` and
`mobile.oneplus8.bootloader.automaticRecovery.enable` off. The helper's policy
must have `maximumBootAttempts = 0`. There is no confirmed fallback yet.
Keep generation cleanup off until two distinct bound releases are confirmed.
For a password-only first boot also set
`mobile.oneplus8.encryptedRoot.automaticUnlock = false` and verify the recovery
password independently. Preserve all battery and partition checks.

Copy the matching helper closure first, then run the helper **before changing
the system profile**.

```sh
sudo "$SYSTEM/sw/bin/mobile-android-boot" \
  --policy "$SYSTEM/etc/mobile-nixos/boot-policy.json" \
  bootstrap /run/current-system
```

The running, booted and profile generations must agree. Adoption compares the
existing boot payloads with that generation and the qualified device tree before
adding its immutable generation selector. It retains the original image.
The unbound boot cannot acknowledge the newly bound image.

After a separately scheduled restart into the same generation, wait for Phosh
to start. Use the same helper and policy to run `mark-good`, then `status`.
Check that `current` is bound and matches both `confirmed` and
`last-success.image`. Check that `last-success.bootId` matches this boot's
`/proc/sys/kernel/random/boot_id`. A zero exit code alone can mean that the
helper skipped acknowledgement. Keep the profile unchanged if any check fails.

Only then enable the menu and automatic recovery on the next signed
generation. A fallback to a menu-free first system still requires manual
attention. Verify the booted image and profile separately, inspect the
selection marker with the helper's `menu` command (which consumes it) and
acknowledge the recovered boot before attempting another managed update.

An initial privileged SSH import may be necessary before the phone trusts the
controller's public key. Legacy `nix-store --export/--import` drops signatures;
after booting the trusted-key configuration, refresh those public signatures:

```sh
nix store copy-sigs \
  --store "ssh-ng://${PHONE_SSH}?remote-store=daemon&max-connections=1" \
  --substituter daemon --option http-connections 1 --recursive "$SYSTEM"
```

This transfers public signatures only. Subsequent signed closure copies use the
ordinary unprivileged SSH store connection. Never disable `require-sigs`.

## Installation boundaries

The [installer](../../../pkgs/mobile-android-boot/boot.py) consumes the standard
[NixOS Bootspec](https://github.com/NixOS/rfcs/blob/master/rfcs/0125-bootspec.md)
and a device extension containing the Mobile NixOS initrd, device tree and
[Android v2 boot geometry](https://source.android.com/docs/core/architecture/bootloader/boot-image-header).
It builds the image at installation time, avoiding a toplevel/image dependency
cycle and avoiding Android build tools in the runtime closure. Stage 1 selects
the exact generation named in the image, independently of the mutable profile.

Installation requires the configured hostname, OnePlus 8 compatible string,
encrypted-root backing UUID, Linux slot A, boot partition UUID/size, at least 30%
battery and a battery temperature between 0 and 40 °C. Android B, firmware and
calibration partitions are left intact. The implementation is intentionally
limited to the qualified encrypted layout and 96 MiB Android v2 boot partition.

Root-owned `/var/lib/mobile-nixos/boot` retains content-addressed current and
previous images, records and an interrupted-transaction journal. Corresponding
Nix GC roots retain both generations. Matching installation is a no-op; a changed
image is directly written, flushed and verified by a full direct read. Recoverable
write/metadata failures restore the previous image and records. Retention is
bounded to two images after completed transactions.

```sh
sudo mobile-android-boot status
sudo mobile-android-boot recover
```

`recover` explicitly restores an interrupted transaction's previous image and
verifies it. It does not change the NixOS profile; reconcile that profile before
the next install. A failed recovery keeps the journal and images for diagnosis.

A legacy manual generation built without the external bootloader has no
installer hook. Its retained image remains available for recovery, but ordinary
`nixos-rebuild --rollback` cannot reinstall that legacy generation. Standard
rollback must target a generation built with this installer enabled; qualify
that path once a second managed generation is retained.

## Retained-generation menu

`mobile.oneplus8.bootloader.generationMenu.enable` enables the stage-1 menu;
`generationMenu.timeout` defaults to five seconds and accepts 1–60 seconds.
Touch or a Power/Volume button pauses automatic boot until a selection is made.
A recovery request opens the menu with automatic boot already paused.

The installed generation continues with its running kernel and initrd. Selecting
the retained previous generation verifies its image and store payloads, installs
that matching boot image, and reboots through the OEM loader. It changes the
default boot image persistently, while leaving the NixOS system profile unchanged.
Run the normal signed `nixos-rebuild boot` workflow to install a desired default
again. The menu retains two images. Automatic fallback requires the separate
`mobile.oneplus8.bootloader.automaticRecovery.enable` option. With its default
limit, two unacknowledged attempts trigger selection of the last confirmed
image at the next boot check. A hang before the desktop timer starts may
require a manual restart.

The backend runs from the unlocked installed root in private mount and UTS
namespaces. Physical root UUID, model, slot and partition checks still apply;
the child hostname comes from the immutable boot configuration. Inspection can
run below the installation battery threshold; writing a different image cannot.
The initrd does not need its own Python interpreter or Nix daemon. Standalone
recovery keeps system storage unmounted and does not run this backend.

A single boot partition write is **not power-loss atomic**. Signed store transfer
and immutable generation selection do not establish enforced boot integrity
while the OEM bootloader is unlocked. Independent recovery installation and
eventual bootloader integrity enforcement remain separate project requirements.
Automatic signing/promotion for a single build-and-deploy flake invocation also
remains separate; the qualified controller workflow builds, signs, then invokes
standard rebuild with the exact store path.

## eUICC provisioning

The opt-in `lpac-private-input` package supports `profile download -a -`, reading
one newline-terminated activation code from stdin. It adds nothing to either
phone's system closure. Build it on the smart-card reader host's architecture:

```sh
nix build .#lpac-private-input --no-link --print-out-paths
```

Use the repository helper from an interactive terminal on the reader host:

```sh
sudo python3 scripts/euicc-download --lpac LPAC_STORE_PATH/bin/lpac --check
sudo python3 scripts/euicc-download --lpac LPAC_STORE_PATH/bin/lpac
```

It selects the Alcor PC/SC reader using both name and index, checks the eUICC,
and prompts separately for the SM-DP+ address and hidden activation code. A full
`LPA:1$...` code is also accepted at the hidden prompt. Do not put a real code in
arguments, shell history, repository files or diagnostic logs.

For a card installed in the phone, build the optional modem variant for aarch64
on a native builder and copy its closure to the phone:

```sh
nix build .#packages.aarch64-linux.lpac-private-input-qrtr --no-link --print-out-paths
```

Run the same helper on the phone, using its modem's QMI-over-QRTR transport:

```sh
sudo python3 scripts/euicc-download --lpac LPAC_STORE_PATH/bin/lpac --backend qmi_qrtr --slot 1 --check
sudo python3 scripts/euicc-download --lpac LPAC_STORE_PATH/bin/lpac --backend qmi_qrtr --slot 1
```

The phone needs a working QRTR UIM service, a Python interpreter and Wi-Fi for
the download. The backend uses the first QRTR node advertising UIM; use this
workflow only when the intended modem is the sole UIM provider. `--slot` is
one-based. The read-only check prints profile counts, never card identifiers.
No reader, profile switch, ModemManager restart or system rebuild is required.

Downloading and reporting installation to the carrier can transfer an existing
line away from its current phone. The helper leaves the new profile disabled,
preserves existing profiles, and processes only the new download's notification.
A root-only, identifier-free receipt at `/run/oneplus8-euicc-download.json` blocks
another attempt until its result and card state have been inspected. Carrier
acceptance, service activation and Linux IMS/calling remain separate checks;
a successful profile download does not establish any of those.

On a new sysmoEUICC1-C2G, explicitly disable its factory TS.48 test profile
before enabling an operational carrier profile. The card rejects implicitly
switching from test to operational, as described in
[sysmocom's manual, section 7.3.2](https://sysmocom.de/manuals/sysmoeuicc-manual.pdf).
Retain the test profile. Identify each profile with `profile list`; LPAC accepts
its `isdpAid` as well as its ICCID for `profile disable` and `profile enable`.
Inspect pending notifications after changes and process those for the carrier
profile; do not send unrelated test-profile notifications to the carrier.

Focused helper tests run without a card or carrier:

```sh
PYTHONDONTWRITEBYTECODE=1 python3 scripts/tests/test_euicc_download.py
```

## Automatic modem startup recovery

The boot-transfer recovery policy permits one modem-only RC2 power cycle when the real Sahara loader reports a validated debug-mode
HELLO. On October 7, a command-mode test on one handset produced
that actual HELLO, one reset, a fresh complete firmware transfer, Mission
channels and all six runtime ELF acknowledgements (603,100 bytes), followed
by modem registration. No memory table or dump was requested. This proves the
controlled debug-startup branch; it does not reproduce a spontaneous firmware
crash or establish runtime recovery after active voice or system suspend.

`hardware.embeddedSdx55.bootTransfer.recoverDebugMode` and `recoveryMethod`
are shared defaults. The OnePlus 8 module supplies the matching controller,
fixed board-reset sequence and D3hot kernel features. The owner consumes one
reset admission per boot, checks NetworkManager's durable and live Cellular
intent, rejects active voice owners and prior suspend, and verifies fresh
transport and firmware readiness before admitting the radio. It does not
change the user's selected APN or retry an ambiguous reset. Generic PCI bus
reset remains unsuitable for this handset.

The ordinary outputs do not include the forced-debug test, trace recorder or
voice admission gate. The historical diagnostic comparisons below describe
the evidence that preceded this shared integration. Deployment and the
Cellular-Off boot check are recorded separately from the controlled test.

## Modem controller lifecycle diagnostic

The awake controller-removal experiment enables
`mobile.development.pcieControllerRebind` for an awake PCIe controller
removal/reprobe test. Ordinary phone outputs leave this disabled.

The diagnostic requires a fresh boot with no previous suspend attempt and a
continuous sleep inhibitor. It is not qualified for removal after failed system
resume: the controller may have powered down resources which generic PCI
teardown still accesses. Resolve that boundary before enabling this in shared
automatic recovery. A successful PMIC reset write or recreated PCI device alone
does not demonstrate recovery; require a fresh complete firmware transfer,
Mission channels, modem registration and working data and IMS where applicable.
The `system/mobile/modem-handoff-diagnostic.nix` module adds a bounded modem-state recorder
before firmware loading, using the same diagnostic controller kernel. It keeps
voice preparation, runtime, PCM and route services gated by the absent
`/run/sdx55-handoff-allow-voice` file so the reference boot publishes no audio
mailbox. The recorder owns a separate tracefs instance, records only MHI state
metadata and board signal levels, and ends after five minutes. Its failure does
not prevent the ordinary loader from starting. This output does not enable
modem resets or establish successful recovery. After a qualified modem startup,
creating the admission file and starting the voice owners restores normal call
audio on the same boot; do not release it after an unresolved transport failure.

The reset-sequence experiment additionally enables
`mobile.development.sdx55ResetSequence`. Its kernel exposes a root-only,
single-use `warm_reset_once` request in the lifecycle GPIO owner. With RC2
already removed, writing `1` validates the modem PMIC, lowers host STATUS,
executes one stock warm reset, waits 150 ms after the final acknowledged
write, and raises STATUS. Writing `power-cycle` instead compares the separate
power-down and startup resets in stock ESOC, with STATUS held low and a 150 ms
PON completion delay after each reset. Both forms consume the same admission;
neither accepts an arbitrary reset count. A partial reset leaves STATUS low.
The operation never rebinds PCI or starts the firmware loader; those remain
separate supervised diagnostic steps. Ordinary phone outputs have no such
reset attribute. The coordinator must obtain acknowledged SSCTL shutdown
before a healthy transport teardown. These comparisons do not establish
automatic modem recovery or qualify controller removal after failed resume.

The PCI D3hot experiment keeps the same inhibited reset comparison and
adds `mobile.development.sdx55D3hotShutdown`. It requests PCI D3hot after
MHI controller teardown and before parent link removal, matching stock
`mhi_arch_link_off()`. The request is restricted to the embedded SDX55
profile, and logs both the resulting state and error. On unit A, one
inhibited, acknowledged-shutdown comparison preserved the clean modem
failure reason and restored home 5G registration and cellular IPv4/IPv6.
This qualifies the reproduced controlled-teardown boundary. Ordinary phone
images still exclude the patch; automatic recovery and failed-resume removal
remain unqualified.

A separate held-startup comparison recovered Mission without SSCTL, with
the same clean failure reason, but radio-online returned DeviceNotReady.
Its runtime provider advertised 47.692 seconds after Mission confirmation
and received no immutable `662_0_0.mbn` requests. On the same kernel, prompt
EFS/runtime admission advertised after 2.131 seconds, completed all six
requested ELF ranges (603,100 acknowledged bytes), and restored home 5G
with actual cellular IPv4/IPv6. The radio was admitted once, only after those
acknowledgments. This identifies runtime startup timing as a recovery boundary;
it does not establish the original cause of spontaneous handset resets.
A held mode-0 HELLO is not an actual abnormal memory-debug boot. Automatic
recovery, Cellular-Off behavior across boot, failed-resume removal and fresh
voice mailbox ownership still require qualification before production integration.

The boot-transfer experiment integrated that sequence with the boot-transfer
owner. Only the manifest loader's validated debug-HELLO status admits one
RC2 recovery per boot. The supervisor verifies idle runtime owners and
Cellular intent, requires acknowledged D3hot teardown, executes the fixed
power-down/startup request, disables generic bus reset before reprobe, and
requires a fresh transport and complete firmware transfer. An ambiguous or
unjoined operation consumes admission and prevents another attempt.

For a recovered instance, EFS and the runtime provider start promptly after
Mission. The provider's current systemd invocation must acknowledge all six
immutable `662_0_0.mbn` ELF ranges before its start job completes and radio
online is admitted. Ordinary startup retains its existing readiness policy.
The bounded firmware worker exits normally after its startup window; systemd
retains successful preparation as active after that exit. Configuration
switches do not restart this firmware owner. This prevents an ordinary rebuild
or later modem discovery from advertising another provider and waiting for
firmware requests that the current modem instance already completed. Startup
acknowledgment checks and the worker's protocol and time limits remain intact.
The diagnostic keeps voice held and refuses controller removal after any
suspend attempt. Both ordinary phone outputs keep automatic reset disabled;
this output is for boot-owned qualification, not a production recovery claim.

The initial supervisor passed 41 host and native ARM tests. One installed diagnostic
boot on unit A supplied normal HELLO modes 0/1 and performed no reset. Its
complete manifest transfer, prompt runtime loading and ordinary readiness
path restored home 5G and actual cellular IPv4/IPv6 with no failed services.
This verified normal boot integration without exercising the RC2 branch.
The separate hardware qualification below exercises that owner directly.

The held-startup qualification module supplies a separate test entry point for
that boundary. A private, single-use admission names the next system/kernel
and excludes the current boot. The helper consumes admission durably, observes
one held mode-0 HELLO without responding, labels the reset receipt as controlled
qualification, and calls the same RC2 recovery-transfer routine. It verifies
the blocking logind sleep lease against its owning service PID; the boot owner
is bound to that inhibitor throughout the test. Missing admission on later
boots selects ordinary diagnostic startup, rather than repeating the test.
No debug loader result is fabricated, and this configuration does not qualify
an actual abnormal debug-mode recovery.

The forced-debug qualification adds a separately admitted startup test.
After validating a held mode-0 HELLO, it enters command mode, validates
`CMD_READY`, and sends one Sahara `CMD_SWITCH_MODE` request for mode 2.
It keeps the WWAN channel open until the unchanged manifest loader joins,
then closes that lease before reset. The loader must observe the modem's
real debug HELLO before the normal boot supervisor admits a reset. An ignored
or rejected request never substitutes a debug result or authorizes a reset.
The test requests no memory table or dump, records no memory contents, and
retains the ordinary loader and RC2 guards. Its private admission lives in
`/var/lib/embedded-sdx55-debug-qualification`, separate from the earlier held
startup test. Without admission, later boots use the ordinary supervisor.
A successful controlled request would qualify this protocol branch, while
remaining distinct from a spontaneous firmware crash.

The held-startup test passed on unit A using the unchanged diagnostic kernel:
one admitted RC2 transaction, D3hot result 0, a fresh manifest transfer, all six
runtime ELF acknowledgments, home 5G and actual cellular IPv4/IPv6. Runtime
advertising followed Mission by 0.381 seconds. The clean failure-reason digest
stayed unchanged. Same-boot Cellular Off/On disabled and restored the radio
without another reset, but does not qualify an Off boot. Fifty-five unique
host/native tests pass; fourteen qualification cases also run in the separate
helper build. The first DMS client allocation returned QMI 3 Internal before
operating-mode read, then a subsequent service start succeeded. Keep this
initialization race distinct from the successful transport/runtime checks.
The online service now retries that specific read-only allocation failure
at most three times within the same invocation. Other errors stop immediately,
operating-mode writes are never retried, and Cellular Off is rechecked before
an online write. Its 70-second start limit covers the bounded probes and
final mode verification. The deterministic shell regression also runs in
the `oneplus8-online-readiness` flake check on x86 and ARM Linux.
Actual abnormal debug boot, failed-resume removal and post-recovery voice/GNSS
remain unqualified; ordinary phone outputs still exclude automatic reset.

After the controlled recovery, first voice preparation on fresh `mhi1` also
passed on the same boot: mailbox configuration returned 0, the native PCM and
continuous runtime became ready, the route endpoint was published for the
desktop user, and no kernel memory faults appeared. No prior mailbox existed.
This qualifies first publication after the boot-owned recovery; actual speech
and replacement of a previously published mailbox remain separate checks.

### Waydroid screen-off power

`mobile.androidApps.displayPowerSync` defaults on for the shared OnePlus 8
configuration when Waydroid is enabled. A companion service follows Phosh's
`PowerSaveMode` and sends Android explicit sleep/wake events. This lets the
Android activity/display lifecycle stop hidden UI rendering while the container
and background services remain running. It does not freeze or start Android,
change app data, control radios, or suspend Linux. It leaves the qualified GPU
composition and focus/rotation changes intact.

The observer runs as the desktop user; only the bounded Android control adapter
runs as root. It verifies Android readiness and actual wakefulness, serializes
transitions, retries failures, reconciles framework restarts once per minute,
and releases its sleep request on shutdown or loss of the display authority.
It starts with the existing container, so enabling it does not launch Android at
login. Stop/start and real D-Bus owner-change checks run during the native build.

This covers physical display blanking. An Android app hidden behind a native
window while the display remains on still needs separate visibility handling.
Keep music, Signal notification/call delivery, repeated wake responsiveness and
battery-only idle measurements in the qualification matrix. CPU reductions alone
do not establish a battery-runtime guarantee.
