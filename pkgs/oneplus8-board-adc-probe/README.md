# OnePlus 8 board-input diagnostic

This optional development module samples four inputs used by OEM XBL to derive
legacy project information. It does not modify boot firmware, GPIO configuration,
device identity, security fuses, storage or Keymaster. It is not included in either
phone's production closure.

Build [default.nix](default.nix) on native ARM with the target kernel. The package uses
the production kernel's configuration, compiler and complete `Module.symvers`.
The private ADC layout is extracted only from a SHA-256-pinned source file; a
source change requires review and requalification. This diagnostic is not an
upstream driver interface.

Before loading, verify the running kernel store path and the ADC module digest,
and check that the board pins are unclaimed with digital enable registers zero.
Load without parameters first: this checks bindings, private-layout invariants,
mutex acquisition and pin enable state without requesting conversions. Unload
normally, then load with `sample=1` for three samples per input. Never force unload
the existing ADC driver or this helper.

Each conversion holds the existing driver's mutex, checks the pin enable state,
uses the traced OEM request and polls for at most 100 ms plus scheduler latency.
It disables conversion and restores registers `0x42` through `0x46`, verifying
readback. It never replays `CONV_REQ`. A register transport or restoration error
stops the diagnostic and must not be reported as successful restoration. The
helper releases every device/module reference before initialization returns and
has no worker, IRQ handler, service or ongoing sampling loop.

Results use the OEM absolute-voltage scale: reference 1,875,000 microvolts and
full-scale code 28,900, rounded to millivolts. They are analog measurements, not
the Linux driver's default GPIO thermistor temperature readings. Interpreting
them as project straps requires the separately qualified OEM bucket mapping.

`transaction-test.c` exercises successful conversions and failures at every I/O
boundary, including partial writes, timeout, invalid data and mismatched
restoration. It verifies that restoration never reissues the conversion trigger.
These simulated tests do not qualify physical ADC behavior or replacement XBL.
