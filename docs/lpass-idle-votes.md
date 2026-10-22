# LPASS idle hardware votes

Status: native ARM build passed; first Chimera canary rejected for audio startup failure.
Not power-qualified; keep the option disabled.
The shared option `mobile.development.lpassIdleVotes` defaults to false.

## Observation

After the UFS clock fix, Chimera measured about 0.98 W awake with its screen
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
- Keep VA power-domain attachments until after component/provider and clock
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
clock vote. The local candidate passes all 24 scenarios: repeated cycles,
independent owners, optional VA NPL, each partial-enable failure, regcache error,
active/idle teardown, and pinctrl MMIO suppression on clock errors.

The native kernel build on Ideal passed both harnesses and compiled changed
SM8250 objects with warnings as errors. Kernel module metadata and ELF64 AArch64
architecture were checked, and checkpatch reported no errors or warnings.
Its source/config, existing patch stack, unchanged
ModemManager, and persistent ccache compiler are checked against the running
kernel before realization. ARM builds use Ideal/Pyrocene only.

This is a shared codec/clock-provider change, not a safe live leaf-module swap.
Do not decrement debugfs clocks, unload the shared audio stack, or unbind LPASS
devices to simulate the fix. Qualification needs a rebooted Chimera candidate:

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

The exact candidate booted on Chimera with the expected kernel and module build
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
