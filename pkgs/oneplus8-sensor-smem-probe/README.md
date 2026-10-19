# OnePlus 8 sensor selector diagnostic

This manually loaded module tests missing stock motion, light and proximity configuration on
Chimera (OnePlus 8 IN2017). It is not loaded by either phone's configuration.
Build the `hydraJobs.chimera-sensor-smem-probe` output natively on ideal or
pyrocene with persistent ccache.

The bootloader allocates SMEM item 130 with 4,768 zeroed bytes. Chimera's own
stock SLPI firmware expects eleven 372-byte sensor vectors starting at offset
4, each containing two 184-byte hardware choices. Eight 84-byte algorithm
records start at offset 4,096. The currently bundled community firmware expects
three choices per vector, so its layout must not be used for this test.

The saved stock DTBO's IN2017 / project 19855 overlay selects BMI260 (8) with
direction 1. Omitted bus and IRQ fields default to 255 in the vendor parser.
The motion selector occupies offsets 8 through 11: `08 ff 01 ff`.
The light and proximity vectors select STK33502, bus 5, IRQ 136, plus the
stock DT properties and parser defaults. Proximity's `parameter-number = 4`
copies only the first four register values, despite the six-value DT array.
All other vectors, unused fields and algorithm records remain zero. The
module writes only the 18 nonzero configuration words, and restores those
same words to zero after checking every byte of the entire allocation.
All calibration stays outside this package.

The source is OnePlusOSS's `android_kernel_modules_and_devicetree_oneplus_sm8250`,
commit `01fb3921e0f57c338c95f9bcbe1a9938821c7e6d`,
`vendor/oplus/sensor/kernel/qcom/sensor/oplus_sensor_devinfo.c`.
The saved stock DTBO SHA-256 is
`89ea64379e264a574ce05711960693d3dfa3e243a5389e714ab5b9af3716c302`.
The firmware disassembly, rather than the newer public header's three-source
definition, establishes this diagnostic's two-source ABI.

Loading the module validates the device, allocation size and zeroed contents
without changing the table. Its root-only `configured` parameter can be set
only while SLPI is offline with the exact temporary stock firmware path.
While selected, a module reference prevents ordinary unloading. Restoration
also requires SLPI offline and refuses to overwrite unexpected table changes.
The caller must independently verify the stock firmware digest and exact booted
kernel, and arrange a bounded fallback that restores the selector before the
original firmware is restarted.

This is a diagnostic, not a production sensor initialization interface. An
accepted implementation needs firmware/layout matching, boot ordering and
per-device calibration handling, followed by real samples and desktop tests.
Evidence and project progress are kept in XWiki and the flat artifacts directory.
