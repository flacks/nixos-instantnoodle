# Wi-Fi firmware enters dump mode before host wake

18 December 2026 · OnePlus 8 · QCA6390 · Linux 7.3.7

On the [wake delay](wake-gap.patch) RAM boot, the device already reported
dump mode 156.017 ms before the host entered the WMI wake command. The
command cannot be the initial trigger in this trace. The reason the
firmware failed remains open.

## Timer comparison

The [previous run](TAILROOM.md) and this run used the same kernel, DTB,
ath11k PCI transport and mac80211. The new core inserted one 300 ms sleep
after HIF resume, interrupt enable and RX timer rearming. Android was
frozen for this sample and running asleep on the previous one. Unused
Wi-Fi Direct was paused. Neither run sent test packets, calls or texts.
The different Android state limits comparisons between boots.

Times in milliseconds from the end of machine suspend, using the boot
trace clock. Each BHI interrupt is paired with the Wi-Fi MHI state sample
in its own interrupt interval. These are sequential register reads.

| Event | Previous | Delayed WMI |
| --- | ---: | ---: |
| First Wi-Fi MHI IRQ | 13.982 | 21.463 |
| Host M0 transition | Unrecorded | 21.531 |
| First BHI interrupt | 180.741 | 173.331 |
| First RDDM sample, device M0 | 181.417 | 173.524 |
| Host SYS ERROR Detect | Unrecorded | 185.168 |
| WMI host wake entry | 14.200 | 329.541 |
| Driver reset work | 3530.343 | 3523.643 |

The first BHI followed the first Wi-Fi MHI interrupt by 151.868 ms,
compared with 154.725–190.246 ms across five earlier controls. Only the
two latest runs have direct dump-mode samples. CE5 fired 18 times between
the first Wi-Fi MHI interrupt and the first BHI on two of the six runs,
including this one. The other four had zero CE5 interrupts in that window.

The Linux 7.3.7 MHI threaded handler in drivers/bus/mhi/host/main.c
samples device state and execution environment before testing for
MHI_STATE_SYS_ERR. With M0 in the first sample the handler returns.
The host recorded SYS ERROR Detect 11.644 ms later. The second sample
at 3523.312 ms showed RDDM and SYS ERROR. The handler entered the ath11k
callback two microseconds later. The late crash message understates
how early firmware had already entered dump mode. No decoded wake reason
appeared and there were no CE2 or CE3 interrupts between WMI entry and reset.

The RTC woke the host after 79.675 s. All 3,494 events survived. Both
PCI functions remained in D0 at all five snapshots. No PME requester
appeared. DDR recorded 79.642 s at 300 MHz and zero deep residency.
Station resume timed out with -110. The PHY returned success after
3.516 s and the deferred restart completed in order. A regulatory
error (-22), two subsequent starts and four carrier changes failed
the clean recovery checks. Neither prior key warning appeared. The
first association ended locally after 10.008 s. Only the second showed
completed key negotiation. Two Wi-Fi HTTPS requests then succeeded.
Keep notification testing paused until timer controls retain association.

## Next comparison, staged offline

[The IRQ variant](irq-gap.nix) moves the [same 300 ms delay](irq-gap.patch)
between successful HIF resume and copy engine interrupt restoration.
Use the key accounting tree as the common base. The build rejects stacking
both delays. No production module selects either experiment.

Trace the Wi-Fi MHI state transitions and IRQ mapping again. Add these
functions to the previous 42 probes.

- ath11k_pcic_ce_irqs_enable
- ath11k_pcic_ext_irq_enable
- ath11k_dp_rx_pktlog_start
- ath11k_dp_service_mon_ring

Check trace loss, the PCI parent and the timer wake first. [phase.py](phase.py)
requires the three resume calls on the same thread in order, and reports
the time from host M0 to CE enable and any earlier Wi-Fi data IRQs or
monitor timer callbacks. It preserves the old reports for older traces.

If the first dump sample precedes CE enable by a clear margin, with the
intended gap and no early data or timer activity, investigate controller
and firmware state around M3 exit. If it moves after enable, separate CE
from external IRQ and timer restart before attributing a cause. If reset
preempts the command or tracing is incomplete, inspect the raw timeline.
Do not infer success from missing markers. A clean run needs replication.

From this directory, use the key accounting tree and a separate copy with
only irq-gap.patch added. The wake function should match the base exactly.

~~~sh
python3 -B test-irq-gap.py "$before" "$candidate"
python3 -B check.py "$candidate" "$linux"
python3 -B mutations.py "$candidate" "$linux"
python3 -B test-phase.py
python3 -B phase.py "$capture"
~~~
