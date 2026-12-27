# Offline Waydroid base images

This is an explicit provisioning tool for a fresh OnePlus 8 install.
The regular system and its services do not import it.

## Prepare on a Linux host

Use Python 3.11 or newer with procfs. Point `pair` at a detached directory
containing just the two **raw** distribution images. Keep these outside the
repository and the Nix store.

| File | arm64 release | Bytes |
| --- | --- | ---: |
| `system.img` | 20260927 VANILLA | 1,994,985,472 |
| `vendor.img` | 20261022 MAINLINE | 421,629,952 |

The raw SHA-256 values in [prepare.py](prepare.py) match the
[display guard](../waydroid-surfaceflinger/display.patch). The September
vendor image used for some build inputs fails this check. An optional
`SHA256SUMS` must exactly match the two expected lines in system, vendor
order, as produced by `sha256sum system.img vendor.img`. The tool always
hashes the images itself.

Run from this directory. The first command checks the source without
staging. The second copies to a new work directory and verifies the copies.
Allow roughly 2.3 GiB for staging.

```sh
python3 -IB prepare.py "$pair"
scratch=$(mktemp -d)
python3 -IB prepare.py "$pair" --stage "$scratch/waydroid"
```

The destination must be absent and have a private parent owned by the
caller. Only `images/system.img` and `images/vendor.img` enter the staged
tree. The tool rejects extra entries, symlinks, hard links, special files,
existing targets and common live state paths. Keep source and scratch
directories under your control and idle for the duration. No Android
accounts, application data, phone overlays or image identity cache belong in
this archive.

## First initialization on a fresh target

Waydroid 1.6.3's ordinary `init -i` still requests OTA data. Its standard
preinstalled locations under `/etc` and `/usr/share` would also fail the
phone's exact display path check. The separate [first-init.nix](first-init.nix)
artifact adds a one-shot command to a copy of the configured phone package.
Build it separately from the phone configuration using its existing
`config.virtualisation.waydroid.package` as the `waydroid` argument.

```nix
pkgs.callPackage ./pkgs/waydroid-offline-images/first-init.nix {
  waydroid = config.virtualisation.waydroid.package;
}
```

For a separately approved fresh install, place the staged tree at the
previously absent `/var/lib/waydroid` as root. Use root ownership throughout,
0700 for both directories and 0400 for the images. Keep the desktop and
Waydroid stopped. Run the separate artifact's
`bin/waydroid-offline-first-init` once as root on the booted target, without
arguments, before the first graphical login. The wrapper includes coreutils,
GNU sed and procps for setup and timeout handling. Before touching Binder or
writing configuration, the command checks its required commands, work paths
and both images. It rejects existing state, including logs, an overlay or a
partial installation.

The command recognizes the canonical images as preinstalled for that
process alone. Waydroid creates its own Binder, LXC and property settings
and disables the guest updater. It writes the candidate configuration to
`.offline-init/pending.cfg` under the work directory. The command verifies
the generated properties, LXC configuration, seccomp profile and Binder
mappings before publishing `waydroid.cfg` in one no-replace rename. That
last step requires Linux filesystem support for `RENAME_NOREPLACE`.

If initialization fails, keep the desktop and container stopped. Inspect
the private `.offline-init/waydroid.log`, pending configuration and partial
tree in place. The command leaves an existing `waydroid.cfg` untouched and
refuses to initialize over a partial tree. Use a fresh target for a retry.

On success the work directory has mode 0755 for the desktop session. The
images and diagnostic directories stay private. The regular service still
computes the device-specific image cache and checks both original display
files. Do not run an OTA update on this pinned pair.

## Host verification

Set `waydroid` to the trusted Nix output of the configured phone package.

```sh
python3 -IB test_prepare.py "$waydroid"
```

The tests use synthetic images and execute the packaged Python initializer,
config I/O and property generation in a temporary directory. They simulate
device discovery, Binder, host permissions and LXC setup using the packaged
LXC templates. The failure cases cover missing tools, changed paths, late
LXC failure, empty configuration and a competing publication. Actual ARM
initialization, container startup and display mounts still need verification
on a disposable target.
