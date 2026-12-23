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

The OnePlus 8 profile retains the SDX55 link during suspend by default.
[Modem wake tests](modem-suspend-candidate.md) cover incoming calls, SMS and
the limits of the power measurements. [Automatic suspend](automatic-suspend.md)
has a separate policy.

## Capturing a modem recovery over USB

`sdx55-handoff-trace --kernel-log --expected-boot BOOT_ID --seconds 120`
adds a private, forward-only `/dev/kmsg` reader and an isolated function trace.
It retains fault categories and stack symbols/offsets, not raw kernel messages,
task names, pointers or transferred data. `--recovery-functions` additionally
requires the operational recovery callbacks to be traceable and captures their
entry and caller names. It does not request a recovery, reset the modem or change
radio settings. These options require the exact expected boot ID; a restarted
phone cannot be adopted as the original capture.

The recorder uses an exclusively created trace instance. It leaves global tracing
settings alone and requires `devkmsg_read` to be traceable. `ready` reports that
the readers are configured; the later `capture_verified` event proves the
recorder observed its own kernel-log read through the function tracer. A caller
must match their PIDs and boot identity before admitting a separate experiment.
Function records prove entry, not a completed reset or a valid DMA fence.

Stream the JSON records to a private file on the USB host and flush them to disk
as they arrive. Keep the actual capture process supervised and check it is still
running; a stale ready file does not prove a live reader. When using a recovery
ADB daemon, stage the hash-verified Python sources in a private temporary
directory and invoke the pinned Python executable explicitly. Do not assume
`adb exec-out` forwards stdin or that its exit status proves remote success.

Successful cleanup produces `observation_complete` followed by
`instance_removed`. A premature disconnect, lost trace records, unexpected boot,
malformed output or missing cleanup event makes the capture incomplete. The
observation is bounded to 1–1800 seconds, and a blocked USB output fails instead
of extending that limit indefinitely. Close the trace iterator before changing
its tracer; tracefs otherwise returns `EBUSY`. No kernel rebuild is needed when
the required function tracing support is already present.

## Reboot-free modem recovery in normal phone configurations

Use `lib.mkPhone` for the full profile, or wrap an already configured native-voice
phone with `lib.mkOnePlus8OperationalModem`. The constructor sets a default rather
than forcing the owner's choice; an explicit disabled setting wins. Generic base
and legacy diagnostic outputs do not opt in.

`hardware.embeddedSdx55.operationalRecovery.enable` now selects exactly one
`mhi_pci_generic.operational_recovery=1` and one bare
`mhi_pci_generic.operational_pmic_reset` boot option. Do not add the old canary's
manual backend argument. The module requires both kernel recovery capabilities
and rejects contradictory or duplicate arguments before building an image.

The same generation owner supervises cold startup and bounded modem-only
recovery. NetworkManager's live and durable Cellular intent and selected APN
remain authoritative. Old DMA, service and voice owners must retire before a
new generation serves calls/data. An unrelated NixOS switch must keep the
running owner and its generation services; the new boot policy takes effect on
a later explicitly approved boot. There is no automatic phone-reboot fallback.

The 2026-11-03 hardware canary recovered from generation 1 to 3 without rebooting
and passed an owner-confirmed two-way speech check. The first loader exit 75
specifically means a correctly framed memory-debug HELLO, not a generic timeout:
the loader closes without sending a dump command, and the coordinator may use
its remaining bounded recovery round. Full rollout/repeat qualification and
shutdown after an unsuccessful recovery remain separate acceptance work.

Normal kernel composition checks the pinned Linux 7.1.9 source and required
recovery features rather than matching a private phone's complete derivation
hash. Optional netfilter, tracing and USB settings remain part of the owner's
configuration. Every resulting kernel still runs the existing fuzz-zero patch,
actual-source/native tests and configuration-equality checks. Sealed diagnostics
that pass `expectedKernelDrv` continue to require that exact build identity.

For an ownership transition in either direction, install with the normal `boot`
action and reboot through the reviewed deployment workflow. A pre-switch check
refuses `switch`, `test` and live checks when the running kernel's immutable mode
does not match the selected ownership. Operational mode requires both operational
and PMIC reset parameters enabled. Returning to legacy mode requires operational
recovery disabled; if its parameter file is absent, the boot command line must
also be free of an operational recovery request. The pinned NixOS switch helper
runs this check before bootloader installation or any service transition. It
permits boot-only installation and ordinary switches on a matching boot. It only
reads mode files and, for older legacy kernels, the command line; it changes no
modem state.

## Waydroid network snapshot

While the problem is present, run this once from the repository root.
Use an SSH alias for the affected handset. The script runs from stdin
and requires root to query LXC on NixOS. It leaves frozen Android alone.

```sh
ssh "$phone" 'sudo -n bash -s' < pkgs/waydroid-network-check/check.sh
```

The default reads local state only. The uplink is a route lookup for
a documentation address. A VPN or policy route can give a different
path to an actual destination. For a live comparison, each invocation
below also contacts Cloudflare over IPv4 from Linux and, if running,
Android. It may use mobile data. Replies, addresses and app details are
omitted from the summary.

```sh
ssh "$phone" 'sudo -n bash -s -- --https' < pkgs/waydroid-network-check/check.sh
```

- `guest=skipped` means the container was stopped, frozen or its state
  could not be verified. Check again with the affected app open.
- `guest_incomplete` indicates an attach or command failure. A timeout
  can occur if Android freezes during collection. Only interpret a full
  snapshot ending in `guest=complete`. Completion describes collection,
  independent of the HTTP results.
- A changed framework PID, services stuck stopping and no Android default
  route suggest a failed framework restart. Compare two samples before
  restarting anything. Validation refers only to the active Android
  network. On other Android versions the field may be unknown.
- Android's shell UID uses group `inet` for the two HTTPS checks. If normal
  resolution fails with curl code 6 and the Linux-resolved address works,
  check Android DNS. Both requests retain TLS hostname verification.
  If Linux succeeds and both Android paths fail, check the bridge, route
  and service state. Success on new connections leaves individual apps,
  long-lived sessions and other endpoints untested.

Run `python3 pkgs/waydroid-network-check/test.py` for offline fixtures.
