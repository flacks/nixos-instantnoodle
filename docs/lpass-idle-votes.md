# LPASS idle hardware votes

Status: after two rejected startup canaries, the corrected cleanup candidate
passed its first hardware boot, RTC suspend/resume and Earpiece/two-way speech
before and after sleep, with post-call idle clock release. A subsequent
ten-minute sleep measurement completed normally but showed only a small power
change. Repeated-boot reliability and a sustained battery benefit remain
unqualified.
No clock-vote rejection occurred on this successful boot, so
failed-resume recovery itself has only regression-test coverage. Keep the option
disabled by default.
The shared option `mobile.development.lpassIdleVotes` defaults to false.

## Observation

After the UFS clock fix, the test handset measured about 0.98 W awake with its screen
off and 0.56 W in a ten-minute RTC sleep. C52 then captured a complete,
non-overflowing trace: selected USB/UFS/display clocks switched off, while
`LPASS_HW_MACRO` and `LPASS_HW_DCODEC` each retained four prepare/enable references.
This is evidence of held resources, not a measurement of their individual cost.

A fresh read-only check on 2026-10-22 found all ALSA streams closed, RX/TX/VA
runtime-suspended with usage counts zero, and LPASS pinctrl without runtime PM:

| Consumer | Driver | Lifetime in the current source |
| --- | --- | --- |
| `3200000.rxmacro` | `snd_soc_lpass_rx_macro` | Macro/DCodec votes from probe to remove |
| `3220000.txmacro` | `snd_soc_lpass_tx_macro` | Macro/DCodec votes from probe to remove |
| `3370000.codec` | `snd_soc_lpass_va_macro` | Macro/DCodec votes from probe to remove |
| `33c0000.pinctrl` | `pinctrl_lpass_lpi` / SM8250 variant | Both votes from probe to remove |

These are DSP hardware-block votes, even though clock debugfs reports a rate of
zero. Their provider sends vote/unvote RPCs in prepare/unprepare. Disabling a
clock without unpreparing it would not release its DSP vote. The VA macro also
exports the `fsgen` clock consumed by RX/TX, so those ownership paths must change
together.

## Candidate

The patch adapts upstream runtime-PM work by Ajay Kumar Nandam and Ravi Hothi:

- Pinctrl hooks and protected MMIO: upstream commits `f0c565076d56`,
  `b719ede389d8`, and `d798af0a0f27`.
- RX/TX/VA runtime ownership and clock-rate error checks: `b9b23e72abef`,
  `b05482e7ce1b`, `eb667d0fbdd3`, `b8ca90fafe6a`, `4fddda16f939`.
- Explicit macro clock transactions: patches 1–3 of the
  [September 28 series](https://lore.kernel.org/all/20260928-xo-sd-runtimepm-v1-final-v1-0-e3ebade3aeb7@oss.qualcomm.com/).
  This last series was posted; the inspected thread contained no review or merge
  acknowledgement. It is not represented here as an accepted upstream fix.

Local adaptations:

- Prepare/enable all macro clocks on runtime resume, unwind partial failures,
  and disable/unprepare them on idle. Preserve the existing three-second macro
  autosuspend delay instead of also changing it to 100 ms.
- Hold runtime-PM references across prepared SWR and VA `fsgen` output clocks.
- Protect pinctrl reads, writes and read/modify/write transactions with runtime
  PM. Use explicit bulk clock operations: the current `pm_clk_resume()` logs
  per-clock failures but does not propagate them to its caller, so it cannot
  guarantee safe register access after a DSP clock-vote failure.
- Share pinctrl callbacks across all eleven existing SoC variants. The shared
  core must not enable runtime PM without corresponding platform-driver hooks.
- Release active macro/pinctrl clocks during managed teardown after their
  registered consumers/providers have been removed. `devm_pm_runtime_enable()`
  alone only disables runtime PM; the posted explicit-clock conversion otherwise
  loses the PM-clock framework's final clock cleanup.
- Keep TX/VA power-domain attachments until after component/provider and clock
  cleanup. This matters when AudioPD recovery removes and recreates devices.

The existing TX clocked-ZERO voice pacing patch and Q6 clock-owner publication
fix remain present. No modem, PCIe, storage, radio-policy or automatic-suspend
change is included. The ordinary kernel derivation is unchanged with the option
disabled.

## Verification boundary

The regression harness compiles actual source callbacks with counted clocks,
register-cache state and injected failures. The current source fails idle vote
release; the posted macro candidate passes idle/failure checks but fails active
teardown. The pinctrl PM-clock candidate proceeds toward MMIO after a failed
clock vote. The original local candidate passed 24 scenarios: repeated cycles,
independent owners, optional VA NPL, each partial-enable failure, regcache error,
active/idle teardown, and pinctrl MMIO suppression on clock errors.

The native ARM kernel build passed both harnesses and compiled changed
SM8250 objects with warnings as errors. Kernel module metadata and ELF64 AArch64
architecture were checked, and checkpatch reported no errors or warnings.
Its source/config, existing patch stack, unchanged
ModemManager, and persistent ccache compiler are checked against the running
kernel before realization. Native ARM builders compiled the kernel.

This is a shared codec/clock-provider change, not a safe live leaf-module swap.
Do not decrement debugfs clocks, unload the shared audio stack, or unbind LPASS
devices to simulate the fix. Qualification needs a rebooted test handset:

1. Idle with all streams closed for at least 15 seconds (allowing the chained
   autosuspend timers): both DSP votes must reach zero without RPC,
   regmap, SoundWire or clock-reference errors.
2. One playback/capture and one call, then idle: audio must resume and both votes
   return to zero. Check Earpiece and two-way speech because these paths changed;
   unrelated touch/PIN checks need not be repeated.
3. One bounded RTC sleep with cleanup, then verify audio and modem recovery.
   Keep the working retained-PCIe wake configuration intact and automatic sleep
   inhibited outside the approved test.
4. Only after functional checks, repeat the comparable battery sample. Neither
   zero software references nor successful compilation proves a power saving.

Private diagnostic artifacts, exact derivations, upstream patch archives and
RED/GREEN logs are retained outside the public repository. They contain no phone
numbers, SIM identifiers, message contents or audio.

## First hardware canary — 2026-10-22

The exact candidate booted on the test handset with the expected kernel and module build
identities, but no ALSA sound card registered. RX/TX probes failed while applying
pinctrl settings; LPASS pinctrl entered runtime-PM error state. AudioPD remained
running and the cellular stack was up, but voice preparation could not complete.
No playback/call or sleep test was performed. Zero clock counts in this state are
**not** proof of successful idle power management.

The kernel reported an AFE vote request (`0x100f4`) error `0x16`, followed by a
three-second vote timeout for block 3; subsequent unvote requests (`0x100f6`)
reported error `0x1`. SoundWire RX/TX remained deferred for missing interface
clocks. The candidate's error propagation correctly prevented unclocked pinctrl
MMIO, but left audio unavailable.

Source inspection found an untested lower-layer boundary: in the baseline
`q6afe_vote_lpass_core_hw()`, the `client_handle` output argument is never written.
The response callback discards the first response word, while the clock driver
passes its still-zero handle to `q6afe_unvote_lpass_core_hw()`. Basic error
responses for vote/unvote also fall into the unknown-command case instead of
completing the waiting transaction. This is a concrete source defect and a
likely explanation for failed vote release/reacquisition; the exact firmware
response layout and complete causal sequence still need verification.

The existing callback harnesses test local ownership and error unwind; they do
not model firmware-issued handles or APR response correlation. Add that boundary
coverage before another hardware candidate. Preserve the current failed-state
evidence, restore the qualified image with scoped approval, and do not attempt
live unload/rebind of the shared audio clock provider.

### Restoration and protocol correction

The pre-trial image was restored and booted once. Its direct boot readback,
kernel and driver identities match the retained system; both OnePlus8 and
Q6Voice sound cards and the voice/data/IMS services initialize. The working
baseline also logs one `0x16` vote rejection followed by a timeout. Therefore
the reply-parsing defect is real, but is not a complete explanation for the
experimental image's fatal pinctrl startup error.

`mobile.development.q6afeClockVoteTransactions` is a separate, default-off
qualification switch. It enables only the clock transaction correction.
`lpassIdleVotes` also includes that correction, but remains default-off and
unqualified. The first follow-up image should test the protocol correction
without changing the clock lifetimes.

The correction validates response lengths, reads the one-word client handle,
copies it while holding the request mutex, completes basic firmware errors,
and waits for unvote acknowledgement. Clock transactions use their own completion
and a new token per request. A callback spinlock protects completion versus
timeout; unrelated, duplicate and late responses cannot complete another vote.
Port commands and ordinary clock-setting commands keep their existing path.

The reply format is documented in [Val Packett's upstream fix](https://lore.kernel.org/all/20260506204142.659778-2-val@packett.cool/)
and [Qualcomm's downstream implementation](https://android.googlesource.com/kernel/msm-extra/+/48696dd1a1e9bf42b32045253819137717020aa2/dsp/q6afe.c).
This patch adds transaction ownership and acknowledgement handling; it is not
an unchanged upstream backport. It deliberately adds no retry for `0x16` and
does not suppress failed clock prepares.

The harness compiles the real callback and sender functions. A guard page
after each reply catches reads beyond its declared payload. Nineteen cases
cover handles, basic errors, release acknowledgement, send errors, malformed
replies, stale/wrong/duplicate replies, ordinary clock replies, mutex handoff
between two clocks, and 100 acquisition/release cycles. The baseline fails
16 cases; the correction passes all 19. This deterministic transport harness
does not prove hardware token echo, firmware readiness, real IRQ concurrency,
or clock release on actual hardware. A timed-out command can still have been
accepted remotely; no automatic retry is introduced.

Run against a source tree after applying the patch:

```sh
python3 system/mobile/tests/q6afe-clock-votes.py /path/to/kernel-source
```

The same check runs during the kernel's patch phase whenever either experiment
is enabled, and `q6afe.o` is compiled with warnings treated as errors.

### Protocol-only acceptance and combined retry

The test handset booted the protocol-only correction, initialized both sound cards and
voice/data services, and passed the user's Earpiece/two-way speech check. The
captured boot logged no Q6AFE clock-vote errors. With streams closed, both DSP
hardware votes still retained four references, as expected without the idle
patch. This qualifies one boot and an awake call, not hardware unvote handling,
repeated-boot reliability or battery savings. The original `0x16` rejection is
not yet explained conclusively.

Before combining the patches, review found TX's explicit remove/error paths
still detached power domains before managed PM/clock cleanup. TX now registers
its domain release action first, matching VA, so it runs after later resources
are released. This is a shared-driver lifetime correction; SM8250's device tree
may have no attached macro power domains, and this is not attributed as the
cause of the earlier startup failure.

Six additional lifecycle cases preserve the actual probe's action-registration
order, execute the real remove/error callbacks, then release modeled devres
in reverse order. TX fails active removal, idle removal and failed-resume unwind
before the correction; TX and VA pass afterward. Together with the existing
checks, 30 scenarios pass. This model covers PM/domain ordering, not the complete
probe, component teardown, kernel concurrency or actual DSP behavior. The
19-case Q6AFE transport harness remains a separate boundary check.

The combined retry must retain the accepted protocol-only image as its fallback.
Check audio initialization and zero idle votes first, then Earpiece and two-way
speech with release/reacquisition. Do not proceed to sleep or power measurements
if startup or clock ownership fails.

### Combined retry: failed-resume cleanup

The combined image initialized pinctrl, but its first VA macro vote failed
with DSP status `0x16`. The following ten VA probes returned `-EINVAL` without
another clock-vote error being logged. No ALSA card registered. The exact
accepted protocol-only image was restored; both sound cards, voice, data and
IMS initialized with no matching audio-protocol error in that boot's log.

The cleanup path explains a source-level reprobe blocker. A non-transient
runtime-resume failure leaves the device suspended with `runtime_error` set.
`pm_runtime_disable()` does not clear that error. Driver-core cleanup calls
`pm_runtime_reinit()`, but it only resets runtime status for an active device.
Thus re-enabling PM on a new probe can return `-EINVAL` before calling the
driver, even if its original clock request could now succeed.

RX/TX/VA and pinctrl cleanup now call `pm_runtime_set_suspended()` after
disabling runtime PM, including when already suspended. Only an active device
has its clocks released. This clears the error for a future binding without
double-releasing clocks that the failed resume already unwound. It adds no
in-place recovery or automatic retry of a possibly accepted firmware command.
The existing bounded startup reprobe service remains unchanged.

Eight new regression cases failed on the previous cleanup: clock/cache errors
for each macro, and either clock failure for pinctrl. They execute the actual
driver callbacks within a model of the kernel's persistent-error contract,
check that the failed binding cannot retry, then check that cleanup permits a
new binding to resume and release its votes. Two additional pinctrl active/idle
cleanup cases check balanced release. All 40 LPASS cases and the separate 19
Q6AFE cases pass. The model does not execute the complete driver core, a real
reprobe, or firmware; this is not hardware recovery acceptance.

The initial DSP `0x16` remains unexplained. The inspected downstream
[error definitions](https://android.googlesource.com/kernel/msm-extra/+/48696dd1a1e9bf42b32045253819137717020aa2/include/dsp/apr_audio-v2.h#11078)
reserve `0x16` as `ADSP_ERR_MAX`; `ADSP_ENOTREADY` is `0x0a`. Its
[error mapper](https://android.googlesource.com/kernel/msm-extra/+/48696dd1a1e9bf42b32045253819137717020aa2/dsp/adsp_err.c#104)
treats that value as unexpected. These headers do not establish the meaning in
this phone's firmware. Do not label it a transient readiness error or introduce
blind DSP retries. Hardware qualification must distinguish a fresh firmware
response from a locally latched PM failure before considering power savings.

### Cleanup candidate: first boot and call acceptance

The corrected image booted on the test handset with both sound cards and the modem,
data, IMS and voice services ready. With all PCM streams closed, both
`LPASS_HW_MACRO` and `LPASS_HW_DCODEC` reached zero prepare/enable counts.
RX/TX/VA and pinctrl were runtime-suspended with usage zero.

The owner confirmed Earpiece and speech in both directions. A status-only
observer saw both clock counts rise from zero to four for the incoming and
connected call, then fall through three and one to zero after hangup. All PCM
streams closed and the four devices returned to runtime suspend. The post-call
snapshot contained no new matching audio kernel log lines, and audio/modem
services remained active without restarting.

Startup still contains WCD938x ASoC read errors and a no-backend DAI warning;
the accepted baseline has the same error classes and register addresses.
These are not claimed fixed. This boot had no Q6AFE vote rejection, so it
does not demonstrate recovery from the earlier firmware error or explain
`0x16`. The next check is one bounded RTC suspend/resume with audio verification,
followed by a comparable power measurement if it passes. Automatic suspend
remains inhibited; testing on a second handset remained open.

### First RTC resume and post-resume call

The test handset completed one 119-second machine-suspend interval with all eight CPU
deep-idle counters increasing, one PM success and no new PM failure. The trace
was complete and both LPASS hardware votes were zero before and after, with no
LPASS clock activity recorded. The kernel's wake IRQ identified the RTC. Its
handler ran just after the machine-suspend end marker, so the conservative
within-interval trace classifier alone remained unattributed.

The modem, data, IMS and voice services remained available, and Wi-Fi recovered
within the next three-second observation interval. Cleanup restored the sleep
inhibitor and removed the temporary alarm and trace configuration. The owner
then confirmed Earpiece and speech both ways. Clock references again rose
from zero to four for the call and returned to zero after hangup; no new
matching audio kernel errors or audio-service restarts appeared.

This qualifies that single resume and call, not long-term reliability or
deeper SoC residency. The `cxsd`, `aosd` and DDR counters still read zero.
A comparable charge-counter measurement is next; released software votes
alone do not establish a battery saving. The option remains default-off.

### Power measurement after LPASS cleanup (C54)

One five-minute screen-off baseline followed by a ten-minute RTC sleep kept
Power Saver and radio policy unchanged:

| Fuel-gauge estimate | Previous C48 | LPASS candidate C54 |
| --- | ---: | ---: |
| Screen off, awake | 0.983 W / 263 mA | 0.953 W / 239 mA |
| Sleep, including entry and resume | 0.558 W / 150 mA | 0.527 W / 132 mA |

C54 used 20 mAh over 300.643 seconds awake and 22 mAh over the 600.903-second
sleep entry/resume envelope. The observed power differences are about 3% awake
and 6% asleep. The newer sample had a higher battery voltage; current alone
would suggest a larger difference. Short fuel-gauge intervals, charge-state
differences and background activity limit attribution. This does not establish
a large or reliably isolated battery benefit from releasing LPASS votes.

The kernel recorded one successful 599.082-second machine-suspend interval,
increased idle usage on all eight CPUs and no new PM failures. The trace was
complete. RTC IRQ 141 and the interval timing corroborate RTC wake; its handler
appeared 23.652 ms after the machine-suspend end marker. The raw trace-only
`unattributed` result and measurement's conservative `sustained=false` flag are
retained separately from that corroborating evidence.

LPASS votes were zero at every measured boundary. Modem and voice-service
owners were unchanged, network connections recovered, and no new matching
audio kernel errors appeared. Cleanup restored the sleep inhibitor and removed
the alarm and temporary files. CX/AOSS/DDR counters still read zero: deeper
collapse is not established. Next investigate the remaining retained resources
while preserving the qualified modem wake path; do not force clock references
off or treat every retained resource as unnecessary.

### Check clock readiness before publishing pin control

A later boot of the GENI system-sleep candidate failed audio startup before
any suspend. Its audio modules and device trees matched the accepted image;
this does not attribute the failure to the UART change. Restoring the accepted
image restored both sound cards, idle clock release and voice readiness.

The failed boot exposed a gap in the runtime-PM conversion: pinctrl registered
without first enabling its clock suppliers. The first consumer's pin selection
then encountered a DSP clock-vote rejection and left the already-bound pinctrl
provider in persistent runtime error. The bounded startup service retries only
unbound devices, so it retried VA but could not repair pinctrl. The previous
cleanup correction cannot run while the provider remains bound.

Restore the original probe-time readiness check using a temporary runtime-PM
reference, acquired before pinctrl/GPIO publication. A clock failure now fails
probe, allowing managed cleanup to clear runtime error before a later retry.
Successful publication releases the reference through autosuspend; registration
failure releases it synchronously while preserving the original error. The
existing startup retry remains unchanged. No bound provider is forcibly removed,
and no shared DSP or modem reset is added.

In the failed boot the first rejected vote arrived about 12 ms after AFE
publication. In the restored boot both cards were ready before the AudioPD
daemon started. These timings do not establish the meaning of DSP error `0x16`
or prove that all future runtime errors are recoverable.

The regression fixture now compiles the actual pinctrl probe in addition to its
runtime callbacks. Six new cases fail against the preceding patch and pass with
the correction: successful publication, either failed clock, and each of three
registration failures. They check powered publication, balanced references,
cleanup and a successful retry on the same modeled device. All 13 pinctrl cases
and the existing macro tests pass. Four deliberate mutations are rejected:
omitting readiness, either reference release, or runtime-error cleanup.

The tests model registration and runtime-PM bookkeeping; they do not execute
the complete kernel driver core or firmware. The full patch applies without
fuzz to the reconstructed source. Native ARM compilation and a fresh boot are
still required. The next candidate disables GENI system sleep to isolate this
startup correction, preserving the accepted modem wake path and idle clock
policy. Automatic suspend remains inhibited.
