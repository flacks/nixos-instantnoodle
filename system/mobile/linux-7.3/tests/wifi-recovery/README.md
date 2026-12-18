# QCA6390 station recovery after a failed wake

This is a RAM-only experiment for the OnePlus 8 on Linux 7.3.7. The
[PCI D0 experiment](../wifi-d0/README.md) produced a firmware page fault,
a failed offload cleanup and a failed restart. The
[original replay](../wifi-d0/recovery-replay.md) reproduced a stale list
link when a failed start overtook the worker that normally detaches stations.

## Ownership

The retained single station keeps the radio ON after a failed WoW callback.
The callback drops the configuration mutex and gives the existing crash
worker up to five seconds to finish the normal radio halt. The worker drains
TX and detaches interfaces before publishing that handoff. mac80211 holds
the wiphy lock across resume, so the saved station remains valid.

If the worker wins, the callback requests a resume disconnect and returns 1.
mac80211 runs its synchronous restart. The start callback signals the usual
recovery barrier and waits for firmware. It sends no setup command if the
ten-second firmware wait expires. A missing worker returns a resume error,
leaving normal interface removal available. A worker that already halted
the radio owns the asynchronous restart. The worker and callback decide
ownership under the same mutex, including at the timeout boundary.

The disconnect is intentional after firmware loss. Recovery does not
establish uninterrupted association, usable packet wake or a fix for the
firmware page fault. Never use a successful reassociation alone as evidence
of any of those.

## Offline replay

Pass the path to the Linux 7.3.7 tree and the ath11k source directory after
the board patches and the retention patch. Run the original control first.
Apply the recovery patch in a scratch copy, or point the second replay at
the four source files in the [native module output](module.nix).

```sh
python3 -B ../wifi-d0/recovery-replay.py "$retained_ath" "$linux"
python3 -B replay.py "$recovery_ath" "$linux"
```

The fixture extracts list primitives, the halt, the worker's state switch,
the resume callback, start state transitions and recovery barrier,
reconfiguration completion and the mac80211 failure and removal paths.
It replaces hardware commands, interrupts, scheduling and locking with
deterministic stubs. It checks clean and non-retained behavior, early,
absent and late workers, ordinary and timeout-boundary handoff, firmware
timeout and a failed hardware start. Run the replay with assertions enabled
and a C compiler with undefined behavior sanitizer support.

## Hardware discriminator

Keep the prior D0 kernel, boot selector, DTB, PCI driver and wake trigger.
Change only the two initramfs copies of the ath11k core. Check all driver
build IDs before the test. Record the timer without traffic, with the
disconnected Wi-Fi Direct interface paused. Separate the firmware reason,
station resume result, reset, halt, firmware restart, mac80211 completion,
carrier changes and network availability. A missing halt or a queued
second restart during synchronous recovery requires investigation. If the
station never fails, this boot does not exercise the handoff.
