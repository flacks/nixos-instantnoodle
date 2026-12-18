# QCA6390 wake test on OnePlus 8

This Linux 7.3.7 experiment is opt-in. The normal kernel build does not
import `wifi-retention.nix`. The wrapper takes the fully patched kernel
package as its argument. Use it only for a temporary boot, with the matching
ath11k and ath11k_pci modules in the initramfs and a tested recovery route.

## What changes

The upstream mac80211 WoWLAN callback already programs the firmware and
suspends MHI. The board's normal s2idle path instead expects an inactive
radio and powers off PCIe. Running both paths for the same sleep would
either reject the request or drop the association.

* Admit a magic packet as the only trigger for one active station on
  the strict OnePlus 8 QCA6390 binding. Record ownership only after HIF
  suspend succeeds. Reject an unavailable wake route.
* Get the WAKE# input from the RC0 device node. Its pull-up and the
  observed idle level motivate a falling-edge trial. GPIO 81 maps to
  PDC 91 on SM8250. Reading a high pin alone cannot prove wiring or
  polarity. Require the IRQ to be armed, enabled and unmasked in noirq.
* Keep RC0 resources powered during that sleep. The PCI core still
  chooses the endpoint power state. Validate PCI configuration before
  resuming MHI. With wake disabled, keep the existing D3cold sequence.
* Record the firmware reason without logging frames. The modem on a
  separate controller keeps its existing suspend path.

## Offline checks

From `system/mobile`, set `src` to a disposable kernel source after the
normal 7.3.7 board patches. The following runs host tests without hardware.

```sh
d=$(mktemp -d)
cp -R tests "$d/tests"
patch -d "$d/tests" -p1 --fuzz=0 < linux-7.3/tests/wifi-suspend.patch
patch -d "$src" -p1 --fuzz=0 < linux-7.3/patches/ath11k-wifi-retention.patch
python3 linux-7.3/tests/wifi-retention.py "$src" "$d/tests"
python3 "$d/tests/ath11k-strict-suspend.py" "$src" --layer core --require-candidate
python3 "$d/tests/dwc-strict-d3cold.py" "$src"
```

The fixtures exercise the actual C callbacks with mocked PCI configuration,
IRQ data, timers and firmware operations. They do not model the access point,
the electrical signal or the Android notification path.

## Hardware acceptance

Start with WoWLAN disabled and automatic suspend off. Verify the live kernel
and module build IDs, PCI binding, interrupt registration, enabled and disabled
readbacks and normal cellular service. Use a private unicast destination
verified against the handset and its live Wi-Fi interface.

For each sleep, enable only magic-packet wake, take the same trace and
arm an independent RTC fallback. Send a one-byte mismatch first. Check for
a timer wake, unchanged carrier, an uninterrupted boot, no host errors and
service after resume. Only then send the valid pattern during a second sleep.
Require an early resume attributable to the wake interrupt, the matching
firmware reason and a packet timestamp inside the sleep interval. A timer
wake followed by packet delivery is inconclusive for the wake route.
Restore the previous wake policy and boot the installed image after testing.

A positive result would qualify this specific trigger. Real app traffic,
standby current and repeated call and SMS wake still need separate checks.
