# OnePlus 8 Mobile NixOS

This flake provides NixOS modules and packages for the OnePlus 8
(`oneplus,instantnoodle`, Qualcomm SM8250). It uses the pinned Mobile NixOS
device kernel and boot framework. You can evaluate the configuration on x86_64
Linux with test fixtures. Building a system for a handset requires native ARM
Linux and compatible firmware that you supply.

Start with [the phone template](templates/phone/flake.nix) for a Phosh system.
For a provisioned handset, `lib.mkPhone` composes camera, fingerprint, native
voice, call routing and modem recovery. Hardware qualification used a limited
set of devices and firmware versions. Initial installation from stock Android
still needs a verified device-specific partition and recovery procedure.

## Layout

- `flake.nix`: public dependency pins and exports.
- `lib/`: base evaluation and the ordered camera, fingerprint and voice builders.
- `system/mobile/oneplus8/`: shared hardware and phone policy modules.
- `profiles/`: optional daily applications, Android applications and terminal defaults.
- `pkgs/`: maintained user-space packages, kernel module helpers and patches.
- `firmware/`: allowlisted owner-firmware import, catalogue and package API.
- `tests/`: configuration evaluation, offline diagnostics and public-source boundary checks.
- `templates/phone/`: a small operator-owned consuming flake.

The [encrypted-root workers](docs/encrypted-root-workers.md) compile an explicit
operator hostname policy into the existing guarded migration scripts. Backup
custody and per-run storage plans remain operator-owned.

The [offline storage tools](docs/storage-planning-tools.md) render GPT candidate
builders from private capture policies and verify/freeze allowlisted host files.

The [portable diagnostics](docs/diagnostics.md) include recovery/boot fixtures,
offline firmware inspection and the native rebuild helper. Their source belongs
here; operator-specific test identities and storage transactions stay private.

The default base includes Phosh and the hardware plumbing. Daily applications,
Waydroid and the personal terminal profile are opt-in. Adding a flake input does
not install its applications into a system closure.

## Firmware and per-device configuration

Supply your own modem, runtime DSP and sensor firmware packages using
`mobile.oneplus8.firmware.{modem,runtime,sensors}`. No proprietary firmware images
are distributed here. The [owner-firmware importer](firmware/README.md) exports
43 hash-pinned generic payloads from owner-supplied directories or a read-only
stock modem image, and `lib.mkFirmwarePackages` produces these package layouts:

| Package | Required layout |
| --- | --- |
| `modem` | `lib/firmware/qcom/sdx55m/` and `lib/firmware/.oneplus8-sdx55-set-id` |
| `runtime` | The layout consumed by `pkgs/sdx55-runtime` |
| `sensors` | The manifest/firmware layout consumed by `system/mobile/oneplus8/sensors.py` |

Reuse only firmware compatible with your handset and preserve its own calibration,
modem state and security partitions. A radio APN belongs to NetworkManager/GNOME
Settings; no carrier subscription is baked into this flake.

Your consuming configuration owns:

- Hostname, login credentials and authorized SSH keys; the public default user is
  `mobile`, with no initial password or authorized key. Provision access before installation.
- Backing-root UUID, partition labels and the verified `boot_a` partition UUID.
- Per-unit autofocus and lens-shading measurements.
- Fingerprint/Gatekeeper credentials, wrapped disk keys and independent recovery passwords.
- Personal Home Manager modules, network enrollment and cache trust settings.

`mobile.oneplus8.operator` configures the Phosh user. Set a private
`users.users.<name>.hashedPassword` or another appropriate credential mechanism.
The optional terminal profile accepts `mobile.terminal.homeModules` so personal
shell/SSH configuration stays in the consuming repository. Keep private files
out of public Git history; Nix inputs also place referenced content in the store.

The optional workstation package `oneplus8-owner-tools` exposes the maintained
Mobile NixOS read-only acquisition tools:

```sh
nix run .#oneplus8-owner-tools -- --help
```

It can materialize the qualified vendor/ODM logical/persistent-snapshot images
and export the accepted modem/SLPI, modem runtime, AudioPD, fingerprint, stock
platform and factory voice-calibration inputs. `export-sensors` also produces
the existing sensor provisioner’s two private archives from that handset’s
clean offline persist image and a qualified vendor image. See `support/oneplus-instantnoodle/README.md` in the pinned
Mobile NixOS source for the exact accepted input identities and recipes. It does
not install anything on a phone or add dependencies to the base profile. Keep
raw captures and per-unit calibration private; supported extraction does not
qualify arbitrary firmware replacement or an automated installer.

### Restore sensor calibration

Save the working handset’s `/var/lib/oneplus8-sensors/manifest.json` privately
alongside an independent record of its hostname. Keep it separate from any
replacement archives. It lists the installed files and their hashes. The
exporter's source receipt has a different format.

From this checkout, compare both archives to that trusted manifest before
installing. The offline check needs neither a phone nor root access.

```sh
python3 -IB system/mobile/oneplus8/sensor-state.py \
  --check-for "$PHONE_HOSTNAME" --restore-manifest /private/manifest.json \
  /private/sensor-registry.tar.gz /private/sensor-config.tar.gz
```

For a fresh state directory on the original handset, use the same two archives
and manifest with the updated provisioner. The provisioner checks the running
hostname and hashes the exact sensor files it will install before writing.
It refuses to replace existing state.

```sh
sudo oneplus8-provision-sensors --restore-manifest /private/manifest.json \
  /private/sensor-registry.tar.gz /private/sensor-config.tar.gz
```

The original two-archive command remains available for first provisioning.
Without a prior trusted manifest, it cannot detect another phone’s calibration.
The manifest check assumes a unique, unchanged hostname. It cannot establish
the physical origin of a bundle without reliable backup records.

## Compose a configuration

From the root of this checkout, create a consuming flake in a new directory:

```sh
cp -R templates/phone ../my-oneplus8
cd ../my-oneplus8
cp owner.nix.example owner.nix
```

Set the firmware bundle path in `owner.nix` and supply the credentials and
partition settings for your installation. Keep the bundle outside the flake's
source tree. The consuming build uses `--impure` to read that external path.
If you keep the configuration in Git, make `owner.nix` available to Nix's Git
source filter and keep secret material out of the file.

The template exports `nixosConfigurations.phone`. It uses `lib.mkBase` for
a minimal Phosh system and selects `.eval` as the NixOS configuration.

For the accepted full camera/fingerprint/call stack, use `lib.mkPhone`:

```nix
nixosConfigurations.phone = instantnoodle.lib.mkPhone {
  hostName = "phone";
  modules = [
    instantnoodle.nixosModules.daily
    # Optional: instantnoodle.nixosModules.android
    (import ./owner.nix { inherit instantnoodle; })
  ];
  autofocus = import ./private/camera-calibration.nix;
  shading = ./private/camera-lsc.json;
  fingerprintUsers.mobile = {
    group = import ./private/fingerprint-group.nix;
    handle = "/var/lib/oneplus8-fingerprint-development/gatekeeper/handle.bin";
    secret = "/var/lib/oneplus8-fingerprint-development/gatekeeper/secret.bin";
  };
};
```

For the rear camera, follow the [offline camera restore guide](pkgs/oneplus8-camera-tuning/restore_calibration.md)
to verify the saved focus and lens shading measurements against a trusted
record for that camera module and regenerate the two private inputs.

Supply the group ID used when provisioning the Gatekeeper credential. The handle
and secret paths refer to files on the handset.
Never copy another phone's private credential state. Fingerprint provisioning
and the encrypted-root layout must already be qualified before enabling them.
The builder enables voice *before* constructing captured kernel wrappers; avoid
recreating that ordering by extending only the final kernel configuration.
`lib.withOperator` exposes the same individual constructors for retained diagnostics.

The full `mkPhone` profile selects the generation-owned operational modem
coordinator. `lib.mkOnePlus8OperationalModem` adds the same owner-overridable
choice to an existing full phone configuration. The generic `mkBase` and
explicit legacy diagnostics keep their existing defaults. Set
`hardware.embeddedSdx55.operationalRecovery.enable = false` to opt out.

The enabled module selects the qualified PMIC backend itself; do not append
manual `mhi_pci_generic.operational_*` arguments. Conflicting or repeated mode
arguments fail evaluation. Cellular Off remains authoritative, and the
coordinator does not reboot the phone. Kernel baselines, firmware, native voice,
IMS and GNSS capability must satisfy the module's qualification assertions.

## Display refresh rate

On the Linux 7.3.7 phone profile, open **Settings → Displays → Refresh Rate**
and choose **60 Hz** or **90 Hz**. Apply the change and confirm it to save
the selection. The default is 90 Hz. Changing the power profile leaves the
refresh rate alone, so you can use Performance at 60 Hz.

The panel briefly blanks while it changes modes. An explicit mode in
`phoc.ini` takes priority at startup. A scale setting alone still allows
Phoc to restore the saved refresh rate.

## Camera recording

In the native Camera app, select the rear camera and open **Preferences**.
Set **Video Resolution** to **Full HD** or **4K UHD**, then choose **60 fps**
under **Frame Rate**. The available rates follow the selected lens and
resolution. Leave **Hardware Video Encoding** enabled to record H.264 with
the phone's Venus encoder.

Use the system's Performance power profile for 4K60. A 61-second rear-camera
recording averaged 59.78 fps including startup. Power Saver sustained 1080p60
and gave a lower frame rate at 4K.
Android apps can also record 1080p60 and 4K60 through Camera2 and the Venus
H.264 encoder on qualified Waydroid images. See the available modes and
recording tests in the [Waydroid camera guide](system/mobile/waydroid-camera/README.md).

## Verify and build

From this repository, evaluate the flake and build the fixture checks:

```sh
nix flake check --no-build
nix build .#checks.x86_64-linux.module-contract .#checks.x86_64-linux.source-boundaries
```

Those checks evaluate a minimal ARM system with empty firmware fixtures.
From your consuming flake, evaluate the template's system with your firmware:

```sh
nix eval --impure --raw .#nixosConfigurations.phone.config.system.build.toplevel.drvPath
```

Build on a native ARM Linux machine, or configure an ARM builder in
`/etc/nix/machines`. For example, from an x86 Linux workstation:

```sh
nix build --impure .#nixosConfigurations.phone.config.system.build.toplevel \
  --max-jobs 0 --builders @/etc/nix/machines \
  --option extra-platforms i686-linux --no-link --print-out-paths
```

Before realizing a kernel, check the exact derivation uses native `aarch64-linux`
and the persistent ccache wrapper, with matching kernel/module identities.
The checked-in dependency pins preserve the extraction baseline; update them
intentionally and rerun the relevant hardware qualification.

## Installation, updates and recovery

Initial installation still requires a device-specific, verified partition,
firmware, unlock and recovery procedure. This repository deliberately provides
no blanket flash/wipe command. Automatic vendor/ODM runtime discovery and a
qualified stock-to-NixOS installer remain follow-ups. The current importer proves
identity with accepted owner payloads; it does not qualify arbitrary stock builds.

For the Android guest, [prepare the offline Waydroid image pair](pkgs/waydroid-offline-images/README.md)
before first login. The optional initializer checks the exact base images
and stages the container configuration without downloading an OTA.
Keep existing Waydroid installations and app data separate from this process.

On a provisioned encrypted installation, set the handset's verified
`partitionUuid` before enabling `mobile.oneplus8.bootloader.enable`. Follow
[one-time adoption](system/mobile/oneplus8/README.md#one-time-adoption)
before enabling the generation menu and automatic recovery. The existing installer
binds boot images to system generations and retains the previous image. Preserve
an independent LUKS recovery password and a verified USB recovery path.
Automatic recovery needs a previously confirmed, generation-bound image.
A blank boot state has no such fallback. Preserve the boot records with the
matching releases and verify a first-install path before changing storage. Never
infer that another handset's keyslots or boot policy apply to your device.

Build and inspect the consuming flake before switching it. Unrelated configuration
switches retain the accepted modem/call ownership protections. Desktop package
updates load on the next session rather than terminating a current call/session.
Hardware/kernel changes still require their own recovery and acceptance checks.

## Developing the port

The device kernel and boot framework come from the `mobile-nixos-oneplus8`
input in [flake.lock](flake.lock). This repository owns the shared modules,
packages, patches and tests. Report issues with this configuration in the
[downstream issue tracker](https://git.4ray.co/jean/nixos-instantnoodle/issues).

The [hardware and installation notes](system/mobile/oneplus8/README.md)
describe native voice, power profiles, generation selection and recovery.
[Diagnostics](docs/diagnostics.md) describes offline fixtures and opt-in
hardware experiments. In particular, `mobile.development.sdx55ResumeWakeVote`
and `mobile.development.geniSerialSuspendIrqGuard` default to off and require
their own resume tests. Open release work includes qualifying clean-machine
builds, fresh vendor/ODM runtime extraction and a stock-to-NixOS installer.

## License

Jean Lucas's original code and documentation in this repository are available
under the [MIT License](LICENSE) unless otherwise marked. Existing component
licenses and notices apply to their respective files. Patches and other
derivative works follow the licenses of the corresponding upstream projects.

The MIT grant excludes third-party code and data, including stock-derived
camera tuning tables. Firmware and device-specific calibration are separate
inputs supplied by the owner.
