# Recovering a lost QCA6390 station after thaw

This is an isolated OnePlus 8 RAM experiment for Linux 7.3.7. The normal
configuration does not import it. The previous [hardware run](../wifi-recovery/HARDWARE.md)
lost firmware during the wake command. Restarting the radio inside the PHY
resume callback then timed out. The [timer trace](HARDWARE.md) confirmed
that probing was blocked during this restart. The original firmware crash remains open.

## Replay the earlier image

The synchronous run used one timer wake without packet stimuli.
Include driver core deferral, retry and QRTR probe messages only for
the recording window. Confirm that mhi0_IPCR
is attached to Wi-Fi PCI 0000:01:00.0 and mhi1_IPCR to the modem.
After validating the archive, run the decoder with the directory holding
the trace, result.json and late.fault.

```sh
python3 -B test-probes.py
python3 -B probes.py "$capture"
```

The decoder requires an ordered Wi-Fi deferral, timeout, retry and bind,
plus a lossless ftrace sequence from reset to firmware restart. It keeps
kernel log order separate from the boot-time ftrace clock. A missing
event makes the result inconclusive. A true result identifies a restart
dependency. The cause of the initial firmware crash remains open.

## Test the alternative

Build mac80211 and ath11k together with [module.nix](module.nix). Its
new GPL symbol prevents this ath11k module from loading against the old
mac80211. Reuse the D0 PCI driver from the previous image. Both paths in
the early userspace archive for each module must carry the same object.
Keep the stock system profile and boot partition intact.

The driver waits for the existing crash worker to detach the single
station. Under the wiphy mutex it requests a disconnect, invalidating
the old association, and hands the restart to the existing freezable
workqueue. A restart already queued by the crash worker is reused.
mac80211 holds the suspend queue stop and RX block across the callback
return. The worker takes RTNL and the wiphy lock after thaw. It can now
request the normal ath11k reset and wait for fresh firmware with probing
enabled. The start and reconfiguration timeouts are unchanged.

While work is pending, a new suspend or a competing open or type change
gets EBUSY. If the last station closed, the worker completes the reset
and stops without uploading that station. Device removal cancels this
special handling before dropping RTNL. A failed firmware wait remains
a failed restart. The patch does not promise recovery of wedged hardware.

## Offline replay

Use the previous patched source with station-recovery.patch applied.
A sparse tree suffices for the edited files, drivers/base/dd.c and
the sources listed by the earlier ordering test. The second argument
is an unmodified Linux 7.3.7 tree.

```sh
python3 -B ../wifi-recovery/probe-order.py "$prior"
cp -R "$prior" "$candidate"
patch -d "$candidate" --batch --fuzz=0 -p1 <after-thaw.patch
python3 -B check.py "$candidate" "$linux"
python3 -B mutations.py "$candidate" "$linux"
```

The replay compiles the selected Linux callbacks and the probe gate. It
models scheduling, locking, hardware setup, firmware response, traffic,
station upload and the final stop. It checks the no-worker and late-worker
paths up to the callback error or handoff, and tests list reuse on a
failed start. The close case verifies another open. The unregister case
models teardown winning RTNL. A hardware test must still check for races,
other work touching a detached station, firmware readiness, reconnection,
kernel warnings, and recovery of the original installed configuration.

Report recovery and uninterrupted retention separately. A completed PM
callback or a reassociation does not establish packet wake. Require a
clean timer wake with uninterrupted association and a working link before
trying notification traffic.

## Check the deferred run

Use the matching kernel and the loaded module build IDs for mac80211,
ath11k and ath11k_pci. Trace ieee80211_resume_restart_hw in addition to
the functions used to establish the dependency. Keep tracing across
process thaw and collect 18 samples about one second apart. Each row of
control/link.samples contains uptime in seconds, carrier, carrier change
count and association state. Store no addresses or network names.

Run the archive checker and resume.py before running this classifier.

```sh
python3 -B test-verdict.py
python3 -B verdict.py "$capture"
```

A retry invalidates the old association. A successful deferred restart
requires an ordered handoff, PHY return, probe release, thaw, restart
work, driver start, firmware readiness, firmware restart and driver
completion. Require the driver success message and review any warning.
Use the link samples and counter separately to detect a reconnect.
A missing sample cannot establish retention. An associated station
still needs an independent check of the Wi-Fi data path. A working
cellular fallback can hide a broken Wi-Fi link.

See [the deferred hardware results and cleanup regression](DEFERRED.md) for the first run and the separate offline candidate.

See [the key cleanup and firmware state recording](TAILROOM.md) for the follow-up run and the staged wake timing experiment.

See [the delayed host wake result and IRQ comparison](WAKE-GAP.md) for the first dump recorded before the command.
