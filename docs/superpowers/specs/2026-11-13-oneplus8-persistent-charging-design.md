# Shared automatic higher-current charging

Author: Jean Lucas <jean@4ray.co>

Status: owner approved design and source implementation on 2026-11-13. No phone
installation, reboot, current request or sleep is authorized by this document.
The previous canaries are retired. The originally approved document has SHA
`38ce3c207c2c6a0f6e6446c5031a8cad635a065f4f3bbdd8d9602749e1b522c0`.

## Intent and existing decisions

Make the qualified fixed-5 V charging path useful on Chimera and Crystal without
running a temporary canary. The target remains a **1.8 A input ceiling and 2 A
battery-current allowance**. Chimera's tested path measured approximately 8.2 W
input and 6 W net battery power. Those observations do not promise 2 A measured
battery current, every thermal condition, or higher-voltage PD support.

Keep the user's charge thresholds, power profile, radios and suspend settings.
Kernel probe and the pre-unlock environment must still start at a requested
900 mA input ceiling. A shared stage-2 policy may subsequently request the higher
ceiling. Qualify that normal policy on Chimera before deploying it on Crystal.
Charging-mode UI is a separate follow-up and must not delay the electrical rollout.

## Source and evidence inspected

- Public configuration master: `b1a09299012f75af6f72d8d3fdd1a932257b44a7`,
  including the reviewed, natively built systemd wake-timer backport. It is
  integrated locally; the remote remains at `1424649`.
- Mobile NixOS local master: `682fdf27da5dd75d9c121a0d2cd7ad126e87229c`.
  Its eight local charging commits are not yet published. The public flake's
  existing Mobile NixOS lock remains `0d4aa3b3`.
- `smb_set_property()` validates the request and serializes assignment to
  `input_requested_ua` with the complete charge-control audit. The only other
  assignment initializes it from the 900 mA board ceiling at probe.
- Detach, thermal fallback and sleep clear physical higher-rate admission, not
  that requested ceiling. Existing source/work/sleep callbacks re-evaluate it.
  `input_current_limit` readback reports the effective programmed limit; it is
  not a readback of retained user intent.
- The qualified higher-current canary DTS is retained in
  `oneplus8-higher-input-20261112-v1/canary-higher-dtb.patch`. It pairs the 1 A
  active fallback, 1.8 A higher input, 2 A higher FCC and real charging-skin IIO
  input. Ordinary DTS currently omits this hardware opt-in.
- The independent timer and observation reviews live in the same artifact tree,
  under `runtime-preparation/timer-and-connection-followups-v1/`. Native binding
  review is approved; it makes no claim of a newly deployed phone fix.

## Approaches and recommendation

1. **Recommended: one stage-2 ceiling request per charger registration.** Reuse
   the existing serialized power-supply setter. The kernel owns source admission,
   temperature hysteresis, thresholds, watchdogs, transitions and sleep recovery.
   This needs no always-running charging daemon or repeated current writes.
2. Change the kernel's initial request to 1.8 A. This would extend higher charging
   into early boot and contradict the retained 900 mA startup contract; defer it.
3. Reconcile the observed rate from a userspace polling daemon. This duplicates
   kernel policy and would mistake correct thermal fallback for lost intent;
   exclude it from this change.

The first approach is the builder's recommendation, not an assertion that the
owner previously approved this unwritten design. The new behavior being reviewed
is an automatic stage-2 request that persists by configuration across boots.

## Hardware capability and shared configuration

Add an explicit, default-off OnePlus 8 hardware option in Mobile NixOS, following
the existing per-device option pattern in `devices/oneplus-instantnoodle`.
Plumb it into the family kernel package as a default-false build argument. When
enabled, apply the same paired higher-current DTS declarations as the qualified
canary. Preserve ordinary 900 mA startup, held 500 mA FCC and active 1 A fallback.
There is no new kernel command-line flag and no changed ADC curve or rate guard.

Expose build-time kernel capability/opt-in metadata for the public module to
assert. A passthru flag alone is not runtime identity proof. Disabled configurations
must retain their existing DTS and behavior. Restrict this capability to the
`oneplus-instantnoodle` device; do not silently enable it on another SM8250 phone.

Add a shared public `mobile.oneplus8.charging` module with an explicit enable and
a `standard` / `higher` mode. Standard requests 900 mA; higher requests 1.8 A.
Higher is the proposed mode default when the feature is explicitly enabled.
Both use the same guarded hardware capability and require watchdog AFP,
held-current accounting and sleep monitoring. Assertions must reject unsupported
source pins or missing required protections.

The feature stays off in generic defaults during source preparation. Candidate
configurations for both phones use this same module with higher selected; no
phone-specific copy of the policy is allowed. Shared normal enablement follows
Chimera qualification and explicit rollout approval. Keep the existing operator,
firmware, USB, audio, Waydroid and kernel-ccache configurations for each phone.

## A small privileged helper, not another hardware owner

Package a fixed-purpose helper and immutable expected charger-module build note
from the selected kernel's `qcom_smbx` module. The build may decompress the module
and extract `.note.gnu.build-id`; production does not parse human-readable
`modinfo` output or trust `uname` alone. The helper may request only 900000 or
1800000 microamps through
`/sys/class/power_supply/pm8150b-charger/input_current_limit`.

Before any request, require the expected OnePlus 8 compatible, bound charger
driver and paired live DT properties, the expected loaded module note, and the
three existing read-only protection parameters. A profile switch can select a
new kernel while the old one remains loaded; that mismatch must deny the request
until the matching kernel is booted. The note must be nonempty and match the
exact packaged bytes. Retain identity checks immediately around attribute access.
No support for manual unbind/rebind hardening is added to this normal-binding work.

The helper makes one setter transaction. It does not infer safety from charger
wattage, USB generation, SOC, an old temperature or an effective-limit readback.
The existing kernel audit remains the authority for all those decisions. An
accepted 1.8 A request with an effective 900/500/100 mA limit is valid lower-rate
operation, not a reason to retry or reset the driver. Log requested and observed
effective limits separately. A missing charger produces no write and can be
handled by later device registration. Identity, setter and readback failures must
be explicit; no failure may be converted into a successful higher-rate report.

If a request could have been accepted but later verification fails, attempt at
most one standard-ceiling compensation only while the exact target identity is
still proven; report the original failure and compensation outcome. Never issue
`STATUS=1`, clear a fault latch, change a charge threshold, manipulate raw regmap,
unbind a driver or recover another component. Loss of the helper does not remove
the kernel's independent protection or authorize unguarded charging.

## Service lifecycle and intent

Use a systemd oneshot, remaining active after successful completion, associated
with the exact charger device. Start once for an already-present charger during
stage-2 startup and on a new driver registration through a narrow udev rule.
Use the existing device/udev lifecycle, not a retry timer or a resume hook that
reasserts a ceiling. Build the service from only its policy, helper and selected
charger module identity; unrelated configuration changes must leave its unit
and active state unchanged.

An explicit policy-mode change may run one new request; disabling/stopping the
policy restores the standard ceiling while the exact charger is still present
and proven. Do not rely on the effective getter to recover the previous requested
ceiling. This is an explicit change of policy to standard, not restoration of an
unknown prior debug request. An unrelated switch, cable cycle or resume must not
overwrite a later lower ceiling chosen through the existing setter.

On removal, skip writes to an absent device. Registration of a new matching
driver instance reapplies the configured mode. A selected-kernel change must not
write through the new helper to an older live module. Do not automatically retry
`EBUSY` during sleep preparation; report a failed admission and remain at the
kernel-controlled state. Normal startup should precede desktop idle-suspend.

Use bounded start/stop operations, root-only fixed arguments, no new network
access and no persistent sleep inhibitor. Restrict writable paths to the one
power-supply attribute; check the actual systemd sandbox permits that write while
denying unrelated writes. Mode persistence is declarative in this change. A later
GNOME control needs a separately designed persisted intent interface; no hidden
settings file or undocumented GUI state is introduced now.

## Electrical policy remains unchanged

Retain full fixed-5 V explicit source admission and the 1.8 A source-capability
requirement; lower sources remain clamped by existing rules. Preserve fresh skin
and cell checks, 36/38-degree skin hysteresis, the existing cell ranges, readback
ordering, five-second current drain, held-charge accounting and watchdog AFP.
Keep 4.4 V float, the separate 4.435 V cutoff and hard cell protections.

Sleep still clears higher physical admission, performs its guarded lower-rate
handling and requires a fresh awake audit before returning higher. The service
adds no sleep operation. Threshold hold remains a separate 500 mA FCC budget;
changing a rate must not start a new charging cycle in the 75–80% band.

## Implementation and verification boundary

Source implementation spans Mobile NixOS's per-device option, family/kernel
argument wiring, optional DTS patch and capability metadata; and the public
configuration's shared module, packaged helper, unit/udev integration and tests.
Exact option names, helper language and small decomposition are builder choices.
Prefer Python already used for the existing qualification helpers unless a
smaller established project adapter satisfies the same identity contract.

Meaningful first regressions must show: higher requested only once with a valid
live identity; mismatched/old module causes zero writes; an accepted request with
thermal-limited readback is not retried; a setter/readback failure cannot report
higher success; and stop/disable requests only the standard ceiling. Include
incomplete note/DT/parameter data, device absence/removal, partial write/error,
sleep `EBUSY` and failed compensation. No fixture may bypass the identity gate to
prove the normal write path. Compare generated units across unrelated changes,
mode changes and kernel changes; verify the udev/device linkage and absence of
timers/restart loops. Prove both enabled phone configurations use the same helper
policy and generic disabled configuration stays unchanged.

Run existing actual-C driver/source/thermal/sleep cases and DTS binding checks
for the optional hardware delta, with no relaxed assertions. Compile ARM only
on Ideal/Pyrocene with local jobs disabled. Every kernel realization must first
prove the production persistent ccache wrapper and exact target configuration.
Review exact source, native artifacts and packed image before a phone packet.
Source compilation uses frozen local Git identities as necessary; keep lockfile
publication separate and do not claim an unpublished revision is remotely usable.

## Hardware rollout and acceptance

No existing physical grant covers this normal policy. A later concrete Chimera
packet must disclose that startup now automatically requests the configured
ceiling, scope the installation/reboot and observation, retain the fallback and
specify whether success keeps the policy for future eligible charge cycles.
Observe ordinary host-source clamping, wall-source improvement, one reconnect,
and one charging-sleep recovery while preserving thresholds and settings. Reuse
existing evidence and avoid unrelated touch/PIN/call checklists.

After Chimera acceptance, prepare Crystal's exact image and scoped approval.
Validate its real skin sensor at the lower rate before higher admission, then
measure its own charging and focused lifecycle behavior. Source success on
Chimera is not physical calibration of Crystal. Failed trials need verified
standard-ceiling restoration and a retained normal fallback, without adding
unapproved reboots or resetting a safety fault.

Keep Vikunja task22 Doing. Record source/integration/hardware evidence separately
in XWiki and the existing Obsidian battery notebook. A bounded room-temperature
rollout does not establish every thermal envelope. Higher-voltage PD, Warp,
charging-only UI and Android removal remain outside this change.
