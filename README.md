# OnePlus 8 Mobile NixOS

Composable configuration for `oneplus,instantnoodle` (SM8250). This repository
owns the shared phone modules, package patches and feature construction. It
pins the maintained Mobile NixOS fork for its device kernel and boot framework;
it does not replace that framework or the OEM bootloader.

This is a development port extracted from working OnePlus 8 installations.
The extraction is being checked against those configurations. It is not yet a
qualified, unattended installer for arbitrary stock phones. Keep Android and
recovery access until the firmware and remaining hardware work is complete.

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

## Ownership boundary

Supply your own modem, runtime DSP and sensor firmware packages using
`mobile.oneplus8.firmware.{modem,runtime,sensors}`. No proprietary firmware images
are distributed here. The [owner-firmware importer](firmware/README.md) exports
43 hash-pinned generic payloads from owner-supplied directories or a read-only
stock modem image, and `lib.mkFirmwarePackages` produces these package layouts:

| Package | Required layout |
| --- | --- |
| `modem` | `lib/firmware/qcom/sdx55m/` and `lib/firmware/.chimera-sdx55-set-id` |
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

## Compose a configuration

Copy `templates/phone`, copy `owner.nix.example` to `owner.nix`, and provide your
verified owner-firmware bundle path. Keep that path outside the source tree;
pass it directly rather than declaring it as a flake input. The consuming flake
requires `--impure` for this external local read. The template uses `lib.mkBase`,
a minimal Phosh evaluation.
Its `.eval` is the NixOS configuration; `.config` and `.pkgs` are also available.
The `hostName` argument overrides the retained device framework's legacy name.

For the accepted full camera/fingerprint/call stack, use `lib.mkPhone`:

```nix
nixosConfigurations.phone = instantnoodle.lib.mkPhone {
  hostName = "phone";
  modules = [
    instantnoodle.nixosModules.daily
    # Optional: instantnoodle.nixosModules.android
    (import ./owner.nix { inherit instantnoodle; })
  ];
  autofocus = import ./private/autofocus.nix;
  shading = ./private/lens-shading.json;
  fingerprintUsers.mobile = {
    group = 2002000;
    handle = "/var/lib/oneplus8-fingerprint-development/gatekeeper/handle.bin";
    secret = "/var/lib/oneplus8-fingerprint-development/gatekeeper/secret.bin";
  };
};
```

These are paths to separately provisioned credentials, not credential contents.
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


## Verify and build

```sh
nix flake check --no-build
nix build .#checks.x86_64-linux.module-contract .#checks.x86_64-linux.source-boundaries
nix eval --impure --raw .#nixosConfigurations.phone.config.system.build.toplevel.drvPath
```

The first two commands apply to this repository; the last applies to your
consuming flake. The checks evaluate a minimal ARM phone with empty firmware
fixtures. They do not certify that fixture as a bootable installation.

Build ARM outputs on a native ARM Linux builder. On an x86 workstation, configure
`/etc/nix/machines` and disable local jobs/emulated ARM platforms:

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

On a provisioned encrypted installation, enable
`mobile.oneplus8.bootloader.enable`, its generation menu and automatic recovery
only after setting the handset's verified `partitionUuid`. The existing installer
binds boot images to system generations and retains the previous image. Preserve
an independent LUKS recovery password and a verified USB recovery path. Never
infer that another handset's keyslots or boot policy apply to your device.

Build and inspect the consuming flake before switching it. Unrelated configuration
switches retain the accepted modem/call ownership protections. Desktop package
updates load on the next session rather than terminating a current call/session.
Hardware/kernel changes still require their own recovery and acceptance checks.

## Source and release status

Initial source baseline: private configuration commit `b412d0e1465f4f3c8952c8c4eafe048b78e2a5f0`
and maintained Mobile NixOS commit `3bd5ca13c1fa18b12f509bd0dd5dedd8c1c8431f`.
Only the reusable source closure was copied, not the private repository history.
Patch authorship and existing component license declarations are retained.
Review licensing/provenance before a general public release; no new blanket
license is asserted over third-party code or extracted tuning facts.

Reusable phone packages, modules and diagnostics now belong here; the consuming
private tree retains operator configuration, historical recovery/signer inputs
and storage-migration transactions that still require parameterization. Remaining release work includes
fresh vendor/ODM runtime extraction, clean-machine build/closure qualification,
deployment acceptance on both phones, and published install/recovery documentation.

The default-off `mobile.development.sdx55ResumeWakeVote` and
`mobile.development.geniSerialSuspendIrqGuard` options retain separate modem and
Bluetooth resume experiments for qualification. Copying their source does not
enable either option or qualify the combined candidate.
