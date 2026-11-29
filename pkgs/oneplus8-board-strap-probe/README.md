# OnePlus 8 board strap diagnostic

An optional, short-lived diagnostic for the exact deployed the test handset kernel. It
does not enter a phone system closure or modify any boot firmware.

Default mode claims SID 4 GPIO 3 and SID 2 GPIO 2 with `GPIOD_ASIS`, validates
their driver caches and physical configuration, then releases them. `sample=1`
temporarily writes VIN selection 0 and pull-up 0, waits at least 5 ms, and reads
bit 0 at offset `0x08`, three times per pin. This reproduces the retained OEM
XBL sequence; Linux's ordinary GPIO read uses a different register, `0x10`.

Both VIN and pull registers are restored and read back on every transaction,
including failed or partial bus writes. Direction, output, enable, IRQ and
digital test registers are never written. The full configuration and unchanged
driver pad cache are checked after sampling and claim release.

The GPIO driver is built in. Its device lock protects its lifetime; the GPIO
claim protects against another GPIO consumer; controller and per-pin mux locks
cover GPIO configuration and new mux ownership. The qualified device tree has
no child configurations for these controllers, and the live collector must
also reject any registered pinctrl map for either controller. Pinconf state
application is not universally serialized by the controller mutex: this tool
is restricted to that verified tree, without concurrent privileged pinconf,
device-tree overlay or debugfs writes. It is not a general GPIO sampling API.

The source gate checks the private layouts and six reviewed ownership/config
sources. Build with native AArch64 builders and the production ccache wrapper,
using the deployed configuration and complete `Module.symvers`. The native
transaction harness injects failures into every bus operation and checks
restoration verification failures. No GPIO claim uses a hardware configuration
callback on the qualified driver.
