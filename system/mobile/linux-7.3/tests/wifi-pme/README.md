# QCA6390 wake requester capture

Use with the [Wi-Fi retention experiment](../wifi-retention.md) on a OnePlus 8.
The Wi-Fi PCIe root port can signal both power management events (PME) and
link bandwidth changes on one interrupt. A wake IRQ alone cannot distinguish
them. Linux 7.3.7 clears Root PME Status in pci_pm_resume_noirq(). Reading
the register from user space after resume loses the original requester.

## Scope and checks

This is an out-of-tree diagnostic for a specific RAM kernel. Nothing in the
normal boot imports it. Apply module.nix to the same unwrapped board kernel
package as ../wifi-retention.nix. It returns the observer derivation path
and checks the exact kernel derivation, configuration and exported symbols.
Run the host tests with a C compiler and Python 3 available.

```sh
python3 -B check.py
python3 -B decode.py /path/to/one/saved/control
```

Before loading, check the live kernel and module build IDs, PCI bindings,
installed recovery image and wake policy. Both PCI functions must be in D0,
and WoWLAN must be disabled. Keep RC0 powered for the experiment. The only
PCI reads in the observer are from the root port. The observer never writes
PCI configuration, acknowledges a pending PME or changes IRQ masks.

Use just one s2idle request with an independent RTC alarm, no test traffic,
no peers or group on Wi-Fi Direct and no interface changes during suspend.
Record the observer's root-only results parameter before and after the
request, along with PM trace data using the boot clock. Always disable the
temporary wake policy, clear the test alarm, remove the trace instance,
unload the exact observer and restore the installed boot after capture.

## Interpretation

The baseline and four device PM callback entries give five snapshots in order.

| Phase | When sampled |
| --- | --- |
| 0 | Probe, before arming Wi-Fi wake |
| 1 | Wi-Fi endpoint starts noirq suspend |
| 2 | Root port starts noirq suspend |
| 3 | Root port starts noirq resume, before the PCI core clears PME |
| 4 | Endpoint starts noirq resume, after root resume |

Decode the requester only while bit 16 of Root Status is set. Bit 17 reports
another pending event. Treat the first and last reads as separate observations.
Compare the interrupt enable bits with the link status latches. Compare the
wake IRQ to the root IRQ for this boot. The IRQ core clears its armed flag on
wake, before calling pm_system_irq_wakeup(). A firmware event logged during
resume tells when the host parsed it. Its origin time remains unknown.

Check machine_suspend and the remaining RTC time independently of a successful
systemd return. A wake during device suspension cannot qualify a packet,
an app notification, or a standby energy measurement.

## Follow-up timing check

Linux 7.3.7 calls pci_enable_wake() before pci_set_power_state() in
drivers/pci/pci.c, in pci_prepare_to_sleep(). The first path can clear
PME status and enable signalling. The second requests a new power state.
An IRQ anywhere inside the endpoint callback alone cannot distinguish them.

For a subsequent capture, add the seven names from the filter command to the
original nine **before** validating the tracing filter. Check for exact names
on the running kernel, including the compiler suffix. Leave both PCIe PME and
the dedicated wake input enabled. Do not dump network frames. Use a fresh
instance and confirm the filter while tracing is off.

```sh
python3 -B pci-timing.py --filter
python3 -B pci-timing.py --test
python3 -B pci-timing.py --control /path/to/one/saved/control
```

The timing check matches calls on the endpoint's worker within its suspend
callback. It accepts only one system wake, a complete ordered call sequence
and evidence of a Wi-Fi PME. Equal timestamps or missing instrumentation
give no timing verdict. These are software entry timestamps. An interrupt
can lag its cause. The trace does not measure hardware write completion.

The decoder rejects interface changes through the end of the process thaw.
It reports later changes separately so loss of association remains visible
even when the earlier PCIe event can be attributed.
