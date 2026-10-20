# Owner firmware import

`instantnoodle-firmware` reads a narrow, hash-pinned set of generic firmware and
publishes a new private bundle. It never flashes a phone, mounts a filesystem,
or recursively exports Android storage. The current catalogue covers the accepted
IN2017 stock-Android-B firmware: 15 modem boot files, five runtime files and 23
split SLPI files. Another stock release must be qualified and given its own
catalogue; a hash mismatch is an unsupported input, not permission to bypass checks.

Legacy package and marker names containing `chimera-sdx55` identify this shared
firmware set, not a handset's calibration. The default modem package has only
the 15 generic boot files. Each phone's EFS/NV is served separately from its own
local partitions. The runtime provenance limitation described below is separate;
do not infer a complete calibration/privacy audit from the legacy package name.

Build or run the tool from this flake:

```sh
nix run .#instantnoodle-firmware -- --help
nix run .#instantnoodle-firmware -- extract \
  --modem-image /private/stock-modem.img \
  --sensors-image /private/stock-modem.img \
  --runtime-dir /private/extracted-runtime \
  --output /private/owner-firmware
nix run .#instantnoodle-firmware -- verify /private/owner-firmware
```

The two image arguments can refer to the same read-only stock `modem_b` image.
`mtype` reads only `/image/sdx55m/<allowlisted name>` and `/image/slpi.*`; it uses
no write command and requires no privileged mount. Work from an owner-created
regular image file, not a live modem-state partition. Raw partition acquisition
and export of dynamic vendor/ODM files are separate procedures still requiring
qualification.

For already-extracted input directories, replace `--modem-image` with
`--modem-dir` and `--sensors-image` with `--sensors-dir`. Directory files are
opened without following symlinks. Neighboring EFS or calibration files are
ignored and never copied. Existing output directories are never overwritten.
Publication is atomic on Linux; output directories are mode 0700 and files 0600.
The resulting payload bytes are unchanged, including MCFG CRLF line endings.

The runtime directory must contain the existing qualified `firmware.bin`,
`mbn_hw.dig`, `mbn_hw.txt`, `mbn_sw.dig` and `mbn_sw.txt` payloads. Its current
provenance is the owner-extracted development backup, not a fresh stock-B image
reproduction. The importer proves identity with the catalogue. It does not yet
locate these five files automatically in arbitrary Android vendor/ODM images.

Bundle layout:

```text
manifest.json
modem/        15 verified generic boot files
runtime/       5 verified runtime files
sensors/      23 verified generic split SLPI files
```

`manifest.json` contains catalogue identities and sensor ABI metadata, with no
operator filesystem paths or phone identifiers. The catalogue is public metadata;
the proprietary payloads and the resulting bundle stay outside the public repository.
Do not add modem EFS, NV backups, `persist`, sensor registries, fingerprint state,
wrapped keys, accounts or calibration to this input.

## Use in an operator flake

Pass the verified bundle as a direct external absolute path/string in your
private `owner.nix`. Do **not** declare the bundle or its parent as a flake input:
Nix fetches a flake input's entire tree before this API can filter it, including
any accidentally adjacent private files. The template reads an editable local
absolute path instead. This external filesystem read requires `--impure` when
evaluating/building the consuming flake; the public flake's own checks stay pure.
No private repository URL is built into this flake.

```nix
mobile.oneplus8.firmware = instantnoodle.lib.mkFirmwarePackages {
  inherit pkgs;
  bundle = "/private/owner-firmware";
};
```

For example, after setting the template's private path:

```sh
nix build --impure .#nixosConfigurations.phone.config.system.build.toplevel
```

The API rejects input attrsets and context-bearing strings, which may already
have been imported wholesale. It cannot undo a separate earlier import into the
store. Keep the original bundle and all neighboring private state outside flake
source trees and verify the bundle before building.

This returns `modem`, `runtime` and `sensors` packages with the layout expected by
the shared modules. Nix selects only the individual allowlisted files before
importing the source into its store, then checks the complete selected bundle
again during each package build. Sensor metadata records SMEM item 130, 4768
bytes and two hardware choices. Private per-phone registry/calibration provisioning
remains separate. Like all installed firmware, these generic payloads become
readable through the Nix store; the bundle is not a secret-storage mechanism.

Tests cover corruption, truncation, symlink inputs, neighboring private state,
manifest substitution, output preservation, repeatable publication and read-only
FAT extraction. The Nix packages have also been compared byte-for-byte with the
43 accepted owner payloads. `tests/local-boundaries.py --nixpkgs <pinned-source>`
checks the actual Nix source selection with adjacent private-state sentinels and
rejects prefetched-input arguments. Run it locally outside a build sandbox; it
requires access to a writable Nix store. This does not qualify a complete stock-to-NixOS
installation or removal of Android.
