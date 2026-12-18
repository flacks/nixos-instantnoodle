# QCA6390 D0 comparison

Opt-in RAM diagnostic for the same OnePlus 8 kernel and station setup as
[the retention experiment](../wifi-retention.md). Apply keep-d0.patch on
top of that experiment. Only ath11k_pci changes. Keep the kernel,
ath11k core, observer, firmware and MHI sources fixed. Use this module
in the RAM initramfs only. Do not unload the module that owns the active
Wi-Fi connection.

In the strict station path, verify the dedicated IRQ, require a clean
D0 device that supports wake from D0, save state, arm PME and read back
the endpoint PMCSR. The PCI noirq callback propagates D0 to the upstream
bridge when the driver has already saved its state. On resume, PCI restores
the saved configuration and disables PME. Leave the normal wake-disabled
and non-strict paths unchanged. Reject unexpected state and failed reads.

From this directory use a scratch copy of the retained kernel source.

```sh
patch -d "$src" -p1 --fuzz=0 <keep-d0.patch
python3 -B check.py "$src/drivers/net/wireless/ath/ath11k/pci.c" "$src/drivers/pci/pci-driver.c"
```

The host fixture runs the changed driver callbacks and the actual PCI bus
suspend and resume functions. Its hardware, IRQ check and register accesses
are mocks. The compiled module also requires the exact original build
configuration, exports and native compiler. Apply module.nix to the board
kernel used by wifi-retention.nix. It returns the module derivation path.

For one packet-free RTC control use the [PCI recorder](../wifi-pme/README.md)
with the previous 16 function entries plus pci_save_state. Require a PMCSR
readback showing D0 and PME enable, a successful GPIO IRQ check, D0 at
both root callback entries, a PME enable write, and no low-power write.
Record any PME before the PCI core acknowledges it. Verify real machine
sleep, independent alarm timing, and carrier continuity before considering
packet tests. A positive result would cover the endpoint and its parent
as a pair. It would leave application wake and energy cost unmeasured.
