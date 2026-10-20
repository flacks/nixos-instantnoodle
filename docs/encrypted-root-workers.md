# Encrypted-root installation and independent password recovery

Both installed OnePlus 8 roots use a generated, separately backed-up recovery
credential in slot 0 and a Keymaster-released key in slot 1. The rendered `provision.py` and `enroll.py` are guarded historical migration
operations, not a general public installer. Do not rerun their completed transactions.

`recovery-passphrase.py` provides the reusable user-password enrollment step.
The optional `oneplus8-recovery-passphrase` flake package installs
`oneplus8-enroll-recovery-passphrase`; it is not added to either phone's base
closure. Run it from the installer/recovery environment or an authenticated
interactive SSH terminal. The command requires the expected LUKS UUID and
occupied slots from the installation manifest, plus a new header-backup
directory under a root-owned directory with mode 0700.

```console
sudo oneplus8-enroll-recovery-passphrase \
  --device /absolute/path/to/encrypted-root.luks \
  --uuid UUID_FROM_THE_INSTALLATION_MANIFEST \
  --expected-slots 0,1 \
  --backup-directory /root/private-recovery/new-enrollment
```

This example deliberately contains no real device identity or credential.
For source execution, use `python3 -I recovery-passphrase.py`: isolation avoids
importing the neighboring migration `copy.py` instead of Python's standard
library. The packaged entry point always uses isolated Python.

Cryptsetup asks privately for an existing credential, then the new password
twice. A third entry tests the new slot independently, without creating a
mapping or using Keymaster. The helper selects a free slot, uses Argon2id,
preserves existing keyslots and tokens, and saves private headers before and
after enrollment. On the current two-slot layout, the password becomes slot 2.
Use a strong password that the owner can enter in the boot recovery UI.

An installer that already holds an existing credential can pass an inherited
sealed anonymous memfd with `--existing-key-fd NUMBER`. The helper never reads
the new password into Python and has no password argument, environment
variable, plaintext output, persistent key-file input or Nix option. A pipe
cannot be replayed for the independent checks; unsealed descriptors and
persistent plaintext key files are rejected. Cryptsetup owns the hidden
terminal prompts. Core dumps are disabled; this does not promise secure
erasure of every buffer inside cryptsetup or the terminal.

An interruption after adding the slot can leave that slot enrolled but
unverified. The helper never deletes a slot automatically. Keep the headers,
inspect the updated metadata, and verify the password before allowing the
installer to finalize automatic boot. Existing recovery remains available.
Cryptsetup's own metadata locks remain enabled; the manifest checks do not
authorize concurrent external rekey operations. Serialize installer changes.

`current-password.py` is the guarded owner launcher for already provisioned
reference devices. A private, per-device manifest pins the running boot,
system/profile, backing-image identity and header, qualified firmware, wrapped
credential, and both Python sources. It currently accepts the original slots
0/1 and one or two new passwords. `--check` inspects those pins without opening
the key provider or adding a slot. Run it with isolated Python (`-I`).

Interactive enrollment releases the existing hardware credential once into a
sealed anonymous descriptor, then delegates hidden prompts and independent
verification to `recovery-passphrase.py`. Two passwords use slots 2 and 3, with
three hidden entries per password. Each verified result and private before/after
header pair is kept separately. A failed second enrollment preserves the first;
the durable attempt marker prevents automatic replay. Inspect a partial result
before preparing another attempt. The launcher does not reboot or change boot
selection, and it is not included in the normal phone closure.

Before a boot-chain experiment, copy the resulting recovery material to
independent protected storage and verify that copy. A header backup on the
same phone is not sufficient recovery custody. LUKS password fallback survives
loss of the Keymaster credential while the LUKS header and ciphertext survive;
it cannot undo a bootloader-triggered disk wipe. Header backups also retain
access paths for credentials that might later be revoked, so protect them.

The shared `encrypted-root.nix` already enables `fallbackToPassword`, and
Mobile stage 1 asks for the recovery password when hardware release fails.
The key-release client currently accepts only the qualified slot-A,
orange-state firmware pair. Changing bootloader/TEE/root-of-trust state must
be qualified using disposable wrapped-key fixtures before assuming automatic
release will continue. Orange-state automatic release does not authenticate
replacement boot software.

The public installer still needs these coordinated stages:

1. Identify the actual handset/variant and validate firmware and physical
   recovery. OEM bootloader eligibility, confirmation and destructive state
   changes are separate from encrypted-root unlock.
2. Extract only required owner firmware/calibration and preserve off-device
   recovery material. Never export another device's identity or provisioning.
3. Create the new LUKS root with a user-entered password before enabling
   automatic release; enroll a per-device wrapped key in another slot. The
   legacy migration can instead add the password in its next free slot.
4. Independently verify both paths, including password recovery with the
   hardware provider unavailable, and verify off-device header custody.
5. Write and verify the reviewed boot image, retaining generation selection
   and standalone recovery. Remove rollback copies or Android only after
   separate qualification; never as a side effect of key enrollment.

For phones locked by carrier firmware, an entirely fastboot-driven installer
is conditional on an authorized unlock/recovery path. The older signed ABL is
still a compatibility candidate, not a qualified installer dependency.

Verification: the opt-in root test below exercises
actual hidden terminal prompts and cryptsetup against disposable images in
`/dev/shm`, with no handset or Keymaster access.

## Explicit worker policy

The shared repository owns the on-device migration implementation. Render the
four workers with an explicit operator hostname allowlist:

```nix
packages.my-root-workers = instantnoodle.lib.mkRootMigrationWorkers {
  inherit pkgs;
  allowedHosts = [ "my-phone" ];
};
```

No hostname allowlist is provided by default. Empty lists, duplicates and names
containing shell/Python/regular-expression metacharacters are rejected at evaluation.
A single hostname is rendered as a tuple, preserving exact membership rather than
substring matching. All remaining worker checks—manifest custody, boot/root/system
identity, firmware/module hashes, slots, memory protection, no overwrite/replay and
cleanup—are retained. Building the package only substitutes the allowlist and
checks Python syntax; it does not contact a phone, alter keyslots, mount an image
or format storage.
The output contains `provision.py`, `enroll.py`, `copy.py`, `current-password.py`
and the unchanged `recovery-passphrase.py` helper, invoked with isolated Python.

Hostnames and synthetic examples do not qualify an arbitrary installation.
These workers retain their historical image size, slot/firmware geometry, source
layout and migration phase assumptions. They are neither enabled nor installed
by the normal phone profile. A new transaction still needs fresh identity data,
reviewed recovery/backup custody and appropriate authorization. Do not replay a
completed historical plan just because its source moved.

`lib.mkRootMigrationTools { inherit pkgs; }` builds the separate optional tool
closure. Host controllers, baseline/approval records, backup paths, age recipients,
transport settings and partition-specific growth plans belong in the operator
repository. It selects the rendered workers through an immutable store path,
records each runner's actual digest and stages the standalone bytes on the target.
No secrets, calibration or transaction identities are Nix inputs here.

## Offline verification

```sh
nix build .#checks.x86_64-linux.root-migration-workers
```

This builds two synthetic allowlists, checks actual emitted membership expressions,
compiles all workers without executing them, and tests sealed anonymous key-fd
framing/cleanup with synthetic data. It never opens the real key provider.

The separate opt-in test uses real hidden cryptsetup prompts against disposable
RAM-backed LUKS files only:

```sh
sudo env ONEPLUS8_MIGRATION_WORKERS=/nix/store/YOUR-worker-output \
  python3 -I tests/oneplus8-recovery-passphrase.py
```

Use a rendered worker package; the `.py.in` templates cannot be run directly.
This integration test does not access a handset, physical block device or Keymaster.
The data-only owner rendering has also been compared byte-for-byte with the
previous accepted worker sources; source parity is separate from a fresh physical
migration qualification.
