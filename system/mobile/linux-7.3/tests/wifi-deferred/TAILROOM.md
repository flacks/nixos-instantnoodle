# Wi-Fi firmware state during station resume

18 December 2026 · OnePlus 8 · QCA6390 · Linux 7.3.7

One unplugged 80-second RTC trial with [the key accounting change](tailroom.patch)
recovered Wi-Fi automatically. Both previous mac80211 warnings disappeared
on this run. Firmware still crashed and the connection dropped. The image
does not qualify for packet wake.

The [previous run](DEFERRED.md) and this one used the same ath11k and
PCI drivers. The RAM image b28998e802a4 changed both copies of mac80211.
Wi-Fi Direct was idle and paused. This time the Android guest was asleep
and running. It had been frozen previously. No test packets, calls or texts
were sent. The RTC interrupt came first after 79.983 s of machine sleep.
All 5,651 events survived. PCI power state was D0 for both functions
in five snapshots. No PME requester appeared. DDR recorded 79.952 s
at 300 MHz and no deep residency.

## The first dump indication precedes the timeout

Offsets below use entry to ath11k_wmi_wow_host_wakeup_ind as zero, 14.200 ms
after machine suspend ended. The IRQ mapping and mhi0 PCI parent were
checked on this boot. Only the Wi-Fi controller supplied MHI samples.

| Offset in ms | Observation |
|---:|---|
| −0.218 | First Wi-Fi MHI interrupt after machine wake |
| 0.044 | CE3 interrupt |
| 166.541 | First Wi-Fi BHI interrupt |
| 167.217 | Device M0 and RAMDUMP DOWNLOAD MODE, host M0 in mission mode |
| 3515.392 | Second Wi-Fi BHI interrupt |
| 3516.091 | Device SYS ERROR and RAMDUMP DOWNLOAD MODE, host still M0 |
| 3516.093 | ath11k status callback from that IRQ thread |
| 3516.143 | ath11k reset worker entered |
| 4476.174 | First CE2 interrupt |

In drivers/bus/mhi/host/main.c, mhi_intvec_threaded_handler reads the
device state and execution environment separately. These samples cannot
date the initial fault precisely. The RDDM status callback requires
transition to SYS_ERR_DETECT, a dump image and an active controller.
The first interrupt therefore produced no callback. The second led to
the reset through ath11k_mhi_op_status_cb in ath11k/mhi.c.

Across five timer traces the first Wi-Fi MHI interrupt preceded the WMI
call by 218–481 µs. The first BHI followed by 154–190 ms. The second
followed the first by 3.348851–3.349244 s. Only the latest trace recorded
controller states. There was no WoW event parser call or decoded firmware
reason on this boot. The earlier D0 page fault cannot be assumed here.
Extending the three-second command timeout would still leave firmware
already in dump mode on the first sample.

## Recovery and link continuity

Station resume returned -110. The PHY callback returned success after
3.523 s. One deferred restart ran after probe release and the start of
process thaw. Reconfiguration completed 4.917 s after machine wake.
NetworkManager initiated two later starts. Regulatory processing still
returned -22. The strict clean recovery check failed.

The first association ended locally after 10.006 s with reason 3.
The second followed 5.167 s later. Only that one showed completed key
negotiation and CONNECTED in the filtered supplicant log. The cause of
the first disconnect is open. Carrier changed four times. Two subsequent
Wi-Fi-bound HTTPS checks returned 200. These show eventual connectivity.

## Timing diagnostic

[The completed comparison](WAKE-GAP.md) recorded dump mode before WMI entry.

[The timing variant](wake-gap.nix) uses [a 300 ms delay](wake-gap.patch)
only on the experimental retained station path. HIF resume and interrupt
enable still precede the delay. Completion initialization stays immediately
before the WMI request. The timeout stays at three seconds. Keep this
diagnostic out of the installed system.

For a new timer control, check the PCI parent again, map the Wi-Fi IRQs
and filter mhi_intvec_states and mhi_tryset_pm_state to mhi0 in the private
trace instance. Keep the same function probes. Compare both timelines
relative to machine wake and WMI entry. A dump sample before entry rules
out the command as a necessary trigger for that failure. If the first dump
moves with the command, investigate its interaction with firmware. Timing
alone cannot establish causality. If the failure disappears, repeat the
timer control and require uninterrupted association and a clean log before
sending any test packets.

With the previous key accounting tree in before, a copy with wake-gap.patch
applied in candidate and a validated recording in capture, run these checks
from this directory.

```sh
python3 -B test-gap.py "$before" "$candidate"
python3 -B test-wake.py
python3 -B test-phase.py
python3 -B wake.py "$capture"
python3 -B phase.py "$capture"
python3 -B verdict.py "$capture"
```

[The phase decoder](phase.py) preserves negative offsets and limits pairing
to the interval before the first observed reset or four seconds after WMI.
A BHI interval needs exactly one state sample to match. A callback must
come from the same thread as that sample. Check probe coverage before
interpreting absent events.
