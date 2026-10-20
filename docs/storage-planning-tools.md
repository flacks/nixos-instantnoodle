# Offline storage planning and artifact verification

These optional tools prepare or verify host files. They do not connect to a
phone, flash a partition, unlock a bootloader or resize a filesystem. They are
not part of the normal phone closure or a qualified public installer.

## GPT candidate builders

`lib.mkUserdataGptBuilders` renders the shared historical implementation with
explicit operator-owned capture identities. There is no default device policy:

```nix
packages.my-gpt-builders = instantnoodle.lib.mkUserdataGptBuilders {
  inherit pkgs;
  policies = import ./private-capture-policies.nix;
};
```

Each policy is keyed by a short lowercase host label and requires exactly
`userdataGiB`, `userdataGuid`, `linuxGuid`, `diskGuid`, `primarySha256` and
`backupSha256`. UUIDs and digests must be canonical lowercase strings. The
retained sizes are 16 or 32 GiB. Actual disk identities and capture digests
belong in the operator's private configuration. Do not supply credentials or
modem/calibration state. Rendered policy values are readable in the Nix store.

The output contains `<host>-build-userdata-<size>g-gpt` scripts, invoked with
isolated Python: `python3 -I /nix/store/OUTPUT/phone-build-userdata-16g-gpt --self-test`.
Build mode requires explicit primary/backup capture paths, their pinned hashes
and an absent or empty output directory. It checks regular-file input, hashes,
disk identity, reciprocal GPT copies and CRCs, entry identities, exact geometry,
alignment and overlap before publishing candidate files and their manifest.
Source captures are not modified. `DEVICE_WRITES_ENABLED=false` remains in the
generated plan; the output does not authorize a storage transaction.

The template retains the historical 4 KiB-sector, 30,513,152-sector LUN, fixed
capture windows, entry indexes and userdata start. It does not discover an
arbitrary phone's layout. Synthetic tests and exact owner-source parity do not
qualify a different model, storage capacity, capture or new migration. Keep
separate reviewed backups, recovery access and transaction authorization.

## File and manifest freezing

`nix build .#oneplus8-artifact-tools` provides `instantnoodle-freeze-file` and
`instantnoodle-verify-manifest`. They use pinned regular-file descriptors,
explicit SHA-256 identities, exclusive output creation and isolated Python.
The manifest helper requires an exact ordered basename allowlist; unlisted
neighbor files are not copied. The manifest hash must come from an independently
trusted record. These tools do not authenticate their caller's approval record.

Failed verification remains failure even if partial files remain in the newly
created private freeze directory. An existing output is never overwritten.
Consume only a successful complete result; do not reuse an interrupted output.

Historical host controllers and approval/backup records stay operator-owned.
They select explicit immutable tool outputs. The public flake embeds no private
paths, transaction identities or programmer payloads.

## Verification

`nix build .#checks.x86_64-linux.storage-tools` renders synthetic 16/32 GiB
policies, rejects malformed policies, exercises the retained eight-case self-tests
and checks candidate boundaries, wrong capture/disk identities, corruption,
symlinks and output preservation. File-helper tests cover exclusive creation,
bad hashes, FIFO/symlink rejection, manifest substitution and unallowlisted
hidden entries. All fixtures use disposable host files without a handset or
physical block device.
