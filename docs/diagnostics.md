# Portable diagnostics and recovery fixtures

The device repository owns the reusable implementation of the retained porting
tools and tests. They are optional build outputs or manually imported modules;
they are not installed or enabled by the base phone configuration.

| Source | Purpose | Inputs owned by the operator |
| --- | --- | --- |
| `pkgs/mobile-boot-trust-test` | AVB, selected-generation and stage-1 execution fixtures | Finished boot image for phone-envelope tests |
| `pkgs/mobile-nixos-root-fixture` | Disposable verity, switch-root, update and rollback tests | Pinned Nixpkgs/Mobile NixOS source; physical-test recovery identity |
| `pkgs/mobile-{initrd-ssh,luks-input,standalone-recovery,verity-ram}-test` | Isolated recovery and encrypted-input checks | Pinned Mobile NixOS source as required by each package |
| `pkgs/qcom-secure-state-probe`, `pkgs/qseecom-{utc-probe,keymaster-lookup}` | Explicit hardware/security diagnostics | Exact target kernel and required diagnostic symbol baseline |
| `pkgs/qseecom-firmware-inspect` | Offline split-QSEECom ELF inspection | Owner-supplied firmware files |
| `pkgs/sdx55-handoff-trace` | Bounded modem transport-state observation | Explicit root invocation on the target |
| `pkgs/lpac-private-input` | Activation code input over stdin instead of process arguments | Private activation fields, entered only at runtime |
| `scripts/mobile-nixos-rebuild` | Standard rebuild invocation with native ARM/ccache preflight | Clean published operator flake, SSH destination, configured native builders |

Run the pure local checks with:

```sh
nix build .#checks.x86_64-linux.portable-diagnostics
nix build .#qseecom-firmware-inspect
nix run .#mobile-nixos-rebuild -- --help
```

The diagnostics check runs C request-boundary harnesses, trace parsing,
physical-proof collection fixtures and rebuild refusal/argument tests. It neither
accesses phone hardware nor performs a rebuild. The firmware inspector runs its
own tests during its package build. The existing AVB/VM, namespace, root-device
and physical boot packages retain their separate prerequisites and manual test
commands; copying their source does not qualify new hardware or authenticated
boot. In particular, the production writable root is not authenticated by these
model fixtures.

Generic opt-in modules live under `system/mobile/`:

- `standalone-recovery.nix` builds an unlocked development recovery environment
  without installed-system mounts or automatic key release.
- `standalone-recovery-canary.nix` adds the existing bounded automatic return.
  Do not use that timer for a storage copy or migration.
- `boot-trust-fixture.nix` accepts `mobileSource` and optional `executable`.
- `physical-root-fixture.nix` requires explicit kernel-source/recovery identity
  inputs and an optional caller-owned AVB public key.
- `modem-handoff-diagnostic.nix` stages the transport observer while keeping voice
  preparation gated until the operator releases it.

Per-run recovery hashes/system paths, SSH authorized keys and a historical physical
AVB signer remain in the operator repository. No default phone identifiers, signer
or firmware is supplied here. Storage migration transactions with host paths,
partition identities and backup custody remain private until parameterized.

The rebuild helper preserves standard `nixos-rebuild` build/test/boot/switch and
rollback semantics. It requires a clean `master`/`main` matching its configured
upstream, checks the exact phone kernel's ccache compiler, disables local/emulated
ARM builds, and uses `/etc/nix/machines`. It never reboots automatically. Its
current preflight expects a ccache-enabled native ARM phone with an external
boot installer; the minimal public evaluation fixture alone is not such a target.

The retained rebuild helper currently evaluates and rebuilds in pure mode; it
has no `--impure` forwarding option. An operator configuration using the template's
direct external owner-firmware bundle therefore needs the documented standard
`nix build --impure` / `nixos-rebuild --impure` workflow instead. Supporting an
explicit impurity option in the helper is a separate follow-up; this extraction
does not silently enable it.

The opt-in [SDX55 retained-link sleep candidate](modem-suspend-candidate.md)
documents the wake implementation, source tests, hardware evidence and remaining
power/audio qualification. It does not enable automatic suspend.
