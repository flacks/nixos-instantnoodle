# OnePlus 8 NFC preflight

This host check reads a saved Linux Android v2 boot image. Supply the SHA-256
of the complete file from a trusted release manifest, including any padding.
Run from the repository root with Python 3 and, for the synthetic tests, dtc.

```sh
export PYTHONPATH=pkgs/oneplus8-input-discovery
python3 -B pkgs/oneplus8-nfc/test_preflight.py
python3 -B pkgs/oneplus8-nfc/preflight.py "$image" --sha256 "$expected_sha256"
```

The validator checks the header and payload digest, then examines the final
device tree. The baseline is the OnePlus 8 with the IST8801 slider enabled
and NFC absent. I²C 1 at 0x984000 must still have only the slider client
at 0x18 and its second address at 0x19. The Linux GENI driver defaults to
100 kHz when `clock-frequency` is absent. The preflight rejects both
`clock-frequency` and `qcom,clk-freq-out` to preserve this baseline.
On the same QUP wrapper, both modes of serial engine 0 and the SPI
mode of engine 1 must stay disabled. Additional direct children with
register ranges overlapping either engine fail the check, even if the
overlap occurs in the second range. TLMM pins 28–31 must stay reserved.
The checker also follows the UFS and USB PHY supply references back
to the expected 1.8 V regulators S4A and L12A. It checks the always-on
S5A parent and the single enabled L12A consumer in this Linux baseline.
The replay expects asynchronous L12A disable, so the preflight also
rejects `qcom,always-wait-for-ack` and regulator coupling on L12A.
See [the BB3 supply](#supply-for-the-bb3-output-driver) for the stock comparison.

The check follows enabled pinctrl consumers, GPIO references and hogs, TLMM
reserved ranges, direct interrupts with inherited interrupt parents, and
extended interrupt lists. An unused SPI state and a disabled PCIe controller
can reference candidate pins. GPIO 7 on the audio controller is independent
of TLMM GPIO 7. For the PM8150 at SPMI SID 0 it checks the GPIO provider and watches
physical GPIO 3. That pin uses offset 2 in reserved ranges, pin 3 in
GPIO or interrupt references and peripheral 0xc2 in raw SPMI interrupts.
The check includes the five
`qcom,nq-*` GPIO properties used in OnePlus `nfc_parse_dt` and the
standard properties in this board tree. It also verifies the SM8250
RPMh provider and its 38.4 MHz parent. A reference to either BB3 clock
in an enabled node's clock or clock assignment lists, or protection
of that clock by firmware in the tree, fails the check. It also rejects
a second enabled RPMh clock provider and indices absent from the
SM8250 provider table, including holes in the table.
It cannot resolve arbitrary interrupt maps, private bindings, firmware
ownership, dynamically registered clients or actual electrical state.

## Wiring evidence and limits

Match the project and SoC revision before comparing an OxygenOS 13.1
IN2017 base tree with its overlay. The base trees kept their order across
the archived slots. The same two overlay payloads moved to different
positions in the second DTBO table. Use the project number to find the
entry in each file. These indices are zero-based.

| Project | Base trees for Kona v2.1, v2, v1 | DTBO A | DTBO B | NFC fragment | IST8801 fragment |
| --- | --- | ---: | ---: | ---: | ---: |
| 19821 | 6, 7, 8 | 2 | 15 | 57 | 72 |
| 19855 | 9, 10, 11 | 16 | 0 | 64 | 80 |

Run the offline lookup on a saved image with a trusted full-file digest.
The table can end before the partition data does. The digest covers both.

```sh
export PYTHONPATH=pkgs/oneplus8-input-discovery
python3 -B pkgs/oneplus8-nfc/test_stock_overlay.py
python3 -B pkgs/oneplus8-nfc/stock_overlay.py "$dtbo" \
  --sha256 "$dtbo_sha256" --project 19821
```

The checker accepts the archived uncompressed v0 format. It requires a
unique match for the model and `oplus,dtsi_no`, checks the address, GPIOs
and slider bus rate, then compares the entire overlay including fixups
with its reviewed digest. A new payload needs independent review. The
reported index identifies a candidate for offline application with
`fdtoverlay`. It cannot identify the tree selected by a live bootloader.

For each base index, applying either slot's matching overlay to either
slot's base produced byte-identical results with dtc 1.8.1. The 24
applications produced six distinct trees. Keep the digest of each
merged DTB with the verified source image digests and tool version.

```sh
python3 -B pkgs/oneplus8-nfc/test_stock_tree.py
python3 -B pkgs/oneplus8-nfc/stock_tree.py "$merged_dtb" \
  --sha256 "$merged_sha256" --project 19821
```

The merged-tree check follows the resolved GPIO, pin state and clock
references. Each of the six trees has 21 explicit RPMh references from
enabled nodes. The primary display references BB2 once. None references
BB3 or CLKD4. This count covers clock lists, assignments, parent
assignments and firmware reservations in the tree. It excludes implicit
firmware requests and dynamic consumers.

Both overlays identify the board option as SN100T and describe
`qcom,nq-nci` at 0x28. The project trees use GPIO 83 for enable.
The generic Kona trees at indices 18–20 use GPIO 6 instead. Compare
`kona-mtp.dtsi` and `kona-pinctrl.dtsi` in each project directory under
`vendor/qcom/proprietary/devicetree-4.19/` at OnePlus SM8250 modules
revision `01fb3921`.

The base trees leave `qupv3_se1_i2c` at `/soc/i2c@984000` disabled
with no bus rate. The NFC fragment enables it. The IST8801 fragment
sets `qcom,clk-freq-out` to 400000, as does fragment 73 for the alternate
Hall sensor on project 19821. This is a vendor request for a 400 kHz shared
bus. It does not measure the bus speed or set the NFC reference clock.
Neither overlay supplies `clock-frequency` on this bus. Keep the Linux
100 kHz baseline for initial comparisons.

| TLMM GPIO | Signal | Stock behavior |
| ---: | --- | --- |
| 7 | Clock request | Input. The overlay omits a separate clock source vote. |
| 83 | Enable | Active high. Shared power control, so toggling it can affect other functions. |
| 110 | Firmware select | Low for normal operation. |
| 111 | Read interrupt | The overlay has zero flags. The driver explicitly requests level high. |

Both projects describe 2 mA drive strength and pull-ups on all four
pins in `nfc_active`. In `nfc_suspend` only the interrupt retains its
pull-up. The other three pins have bias disabled. The stock driver does
not explicitly select these named states. Check the applied state
separately. A pull-up alone cannot establish the level of a driven pin.

Only the NFC client references those six pin groups in the enabled
nodes. The I²C controller has its own `default` and `sleep` states.
The [stock pinctrl binding path](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/1d2678a3548f4825447f17b25a5cc1754c4cd1ae/drivers/base/pinctrl.c#L39-L57)
looks up `default` first. Both archived kernels do the same.
Neither a failed lookup nor an empty dummy state selects the NFC
groups. Neither NFC state name appears as a literal in either kernel.
The NFC suspend and resume callbacks manage IRQ wake.

In OnePlus kernel `1d2678a3548f`, `drivers/nfc/nq-nci.c` requests the
clock input and interrupt in probe. The NFC nodes omit `qcom,clk-src`
and `qcom,nq-vdd-1p8-supply`, which gate the normal clock and regulator
votes in this driver. Suspend arms IRQ wake only if wakeup is permitted
and the IRQ is enabled. Its `OPLUS_BUG_STABILITY` path asserts
firmware select in `nfcc_hw_check` and assigns `NFCC_SN100_B` in probe
even after a failed check. That assignment cannot verify a physical part.

The archived OxygenOS utility `nqnfcinfo` opens `/dev/nq-nci` and
uses the low byte of `NFCC_GET_INFO` to populate `vendor.qti.nfc.chipid`.
The corresponding ioctl returns cached information. In the archived
kernel the probe stores 0xa4 in that same byte. Seeing 0xa4 in Android
would therefore supply no independent evidence of a controller reply.
Opening the node also affects IRQ and firmware select. Leave it closed.

### Board drawing and shared supplies

The OnePlus 8 2EE105-0 schematic, PDF pages 14, 30–31 and 39–41,
shows U2401 as an SN100T. The companion placement drawing identifies
project 19821. The IN2017 internal photographs (FCC exhibit 4653634,
Sporton EP9N2025-01, printed page 37) show an NXP package marked
`100T` in the corresponding area. The drawings and photographs cover
different board revisions. Treat these as design evidence. A fitted
link, exact chip revision or pin direction on a particular handset
still needs independent confirmation.

| Path in the drawing | Implication for Linux |
| --- | --- |
| TLMM 83 → `NFC_EN` → U2401 C4 (VEN) **and** G5 (`NFC_GPIO3_AO`). R2411 pulls this net up to S4A through 15 kΩ. | A high level with the application processor configured as input is plausible. The schematic does not establish the mode of G5. Preserve the existing direction and level. |
| S4A → VDDIO, VDDIO_SE and VDDCIN. VPH_PWR → VBAT and VBATPWR. | S4A is always on in the Linux tree and supplies UFS VCCQ2. It must stay up independently of NFC. |
| TLMM 4/5 → HIF3/HIF4, with R4707 and R4708 pulling the bus up to S4A. | The slider shares the bus. Its L10C sensor supply is distinct from the I²C pull-up supply. |
| PMIC pad 60 → `NFC_CLK3` → R2401 (0 Ω) → H6 (XTAL1). L12A supplies the baseband clock driver. | The drawing specifies 19.2 MHz. L12A also supplies the USB PHY in Linux. Preserve both shared rails. |
| H8 (CLKREQ) → TP2418 and TLMM 7. G3 (CLK_32K) is grounded. | The request has a separate path from the reference clock. The drawing shows no connection to PMIC GPIO 3. That PMIC pin is distinct from G5 on U2401. |
| U2401 secure-element SPI → TLMM 28–31 on serial engine 0. | Keep these pins and this engine outside the I²C work on serial engine 1. |

The PMIC symbol in the drawing says PM8250. Linux identifies PM8150.
The common pad assignment and the earlier PMIC readback support the
BB3 route, but neither establishes a signal at H6. Check the mode of
G5 and the stock handoff before considering a change to VEN. Cycling
a regulator to provoke a response would also affect unrelated devices.

The locations of R2401 and R2411 in the placement drawing line up with
apparent components in both the 2EE105-0 board photograph and the IN2017
FCC photograph. Fifteen neighboring components were used to align each
photograph, excluding both target positions. This supports the proposed
clock link and pull-up on those assemblies. A photograph cannot establish
resistance, continuity or the fitted parts on a different unit.

## Controller clock profiles

The archived OxygenOS ODM image contains separate SN100 profiles at
`/etc/nfc/libnfc-mtp-SN100.conf_<project>`. Read only active assignments
in each file. The local definitions map clock source 2 to PLL and
frequency 2 to a 19.2 MHz reference. This reference is independent of
the host I²C transfer rate above.

| Setting | 19821 | 19855 |
| --- | --- | --- |
| `NXP_SYS_CLK_SRC_SEL` | 0x02 | 0x02 |
| `NXP_SYS_CLK_FREQ_SEL` | 0x02 | 0x02 |
| `NXP_SYS_CLOCK_TO_CFG` | 0x06 | Unset |
| `NXP_CLOCK_REQ_DELAY` | 0x1f | Unset |
| `ENABLE_VEN_TOGGLE` | 0x01 | 0x01 |
| `NXP_EXT_TVDD_CFG` | Unset | 2 |

The timeout and delay lines in the 19855 file are comments. Their
effective defaults are unknown. Neither profile supplies active numbered
TVDD settings. The selector cannot identify a Linux regulator or establish
the voltage on the board. The profiles establish intended settings
only. They cannot confirm which file the running HAL loaded, whether the
reference clock is available, or whether Linux owns the enable pin.
Keep the controller clock and the bus clock separate in any driver trial.
Do not set `clock_ready` from the profile.

Both profiles also include `A00A` value 0x20 in `NXP_CORE_CONF_EXTN`.
The 19821 comment associates it with a 600 µs delay on the first PLL lock
attempt. This describes controller configuration. It supplies no settling
time for the host to use. In particular, the HAL separately compares the
low five bits of a delay field in `A011` against the clock request setting
on one PLL path. The 19821 extension encodes 0x16 in those bits, while
the separate scalar is 0x1f. The effective delay is unknown. Verify PMIC
settled status independently and do not replay either profile at startup.

## What happens to the enable pin

One OxygenOS boot on project 19821 confirmed an active binding for
`nq-nci` at address 0x28 below the 0x984000 controller. Both 0x18 and 0x19
were present on that adapter. Android declared the NFC feature and its
service was registered. The shell did not expose the live device tree or
IRQ wake setting. The bus rate and silicon revision remain unknown. A later
[blank tag check](#stock-blank-tag-check) confirmed NFC-A discovery.

The SM8250 TLMM readings after the return to Linux matched an earlier
Linux capture. They also matched the readings before shutdown and after
a normal power-off and power-button start with USB disconnected. The
battery stayed connected. On the new Linux 7.3.7 boot, the first sample
spanned 39.44–39.46 seconds of uptime. I²C 1 was already present. Two
later samples at 58.30 and 71.96 seconds gave the same result.

| Pin | Direction | Sampled level | Bias |
| ---: | --- | --- | --- |
| 7 | Input | Low | Pull-down |
| 83 | Input | High | Pull-up |
| 110 | Input | Low | Pull-down |
| 111 | Input | Low | Pull-down |

Linux displayed `func0` and 2 mA on all four lines. In Linux 7.3.7,
`msm_gpio_dbg_show_one` reports only the low three mux bits. It reads
the input bit for an input and the output latch for an output. These
samples establish that an immediate restart from OxygenOS is unnecessary
for the high reading on GPIO 83. They leave the earlier boot stages,
source of the level, rail voltage and shared power ownership unresolved.

To filter existing debugfs listings with GNU awk, use the two pinmux
snapshots in capture order around the GPIO sample.

```sh
LC_ALL=C gawk -f pkgs/oneplus8-nfc/pins.awk "$mux_before" "$gpio" "$mux_after"
```

Use `pinmux-pins` from `pinctrl/f100000.pinctrl` for both snapshots.
The filter requires four unclaimed pins in each and exactly one matching
TLMM controller in the GPIO listing. It emits only the four lines.
Generating a live `/sys/kernel/debug/gpio` listing can also read other
GPIO controllers including the PMIC. The filter limits output only.
Ownership can change between snapshots.

The OnePlus driver changes the same line at several points.

- `nfc_parse_dt` assigns VEN to `disable_ctrl`. At probe, `nqx_probe`
  drives VEN low and then configures firmware select low.
- In both archived kernels, the error and nonnegative read
  paths of the inlined firmware check converge on the same
  [cleanup](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/1d2678a3548f4825447f17b25a5cc1754c4cd1ae/drivers/nfc/nq-nci.c#L1593-L1598).
  It requests FIRM low and then VEN low before storing 0xa4 and
  registering the reboot notifier. A separate
  [build option](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/1d2678a3548f4825447f17b25a5cc1754c4cd1ae/drivers/nfc/nq-nci.c#L1969-L2004)
  in the source can reassert VEN. The two paths must be distinguished
  when comparing other builds.
- All six distinct trees omit `qcom,nq-esepwr` on the NFC node.
  In the `OPLUS_BUG_STABILITY` power-off path, when this separate
  secure element power GPIO is unavailable, an active SPI vote leaves
  VEN unchanged. This is a possible dependency in the driver. The
  comparison did not establish that a vote was active.
- The reboot notifier `nfcc_reboot` drives VEN high. Driver removal
  drives it low and unregisters the notifier. The I²C driver provides
  no shutdown callback. The bootloader runs before Linux, so the later
  high input cannot be attributed to the notifier alone.

In all six distinct OxygenOS trees, the 20 GENI SPI masters were
disabled. The only TLMM reference to pin 83 in the GPIO lists was
`qcom,nq-ven`. The matching stock kernel keeps the SPI vote in software.
It initializes that vote after driving VEN low in probe. Its ordinary
last close leaves VEN unchanged, as do transfer errors. CLKREQ is
configured as an input. We found no read of it on the normal paths.
These observations narrow the set of potential Linux users. They
cannot establish electrical ownership at handoff.

Even the stock `ESE_GET_PWR` query can affect the next power decision.
For SN100 the vendor driver calls `sn100_ese_pwr` with argument 3.
In the stability path it reads VEN and copies the result into
`spi_ven_enabled`. The archived kernel contains that update as well.
Exclude this query from passive comparisons.

The archived OxygenOS ODM library `/lib64/nfc_nci.nqx.default.hw.so`
labels runtime type 11 as `sn100T`. Its transport cleanup skips the
`ENABLE_VEN_TOGGLE` lookup and the conditional power-off call for
this type, then reaches file release. Both project profiles set the
toggle to 1. Reading that setting alone would predict the wrong
behavior for this branch.

The library has several other paths to distinguish:

- Both profiles set vendor parameters `A007` and `A08E` to 1 in
  `NXP_CORE_CONF_EXTN`. The initialization path labels `A007` value 1
  as VEN enable. Type 11 skips both direct calls to the legacy GPIO
  helper around firmware download. The [Android implementation](https://android.googlesource.com/platform/hardware/nxp/nfc/%2B/5c4c40d081c4d36703fbaa72934f4150e1e47252/snxxx/halimpl/hal/phNxpNciHal.cc#426)
  has a similar restriction. Neither call establishes G5's mode.
  The autonomous mode setting controls `A015`.
- In `configDiscShutdown`, type 11 skips the `A007` pull-down request
  and the local reset. It can reach an SRAM-to-flash operation and
  discovery configuration before `close(true)`. A zero return from
  the wrapper does not establish that the individual steps succeeded.
  See the [AOSP shutdown implementation](https://android.googlesource.com/platform/hardware/nxp/nfc/%2B/5c4c40d081c4d36703fbaa72934f4150e1e47252/snxxx/halimpl/hal/phNxpNciHal.cc#2493)
  for a related sequence.
- For an open session, only `close(false)` can request `A08E` value 0,
  labeled VEN disable in this library. The [NXP Android HAL](https://android.googlesource.com/platform/hardware/nxp/nfc/%2B/5c4c40d081c4d36703fbaa72934f4150e1e47252/snxxx/halimpl/hal/phNxpNciHal.cc#2279)
  names the same command for card emulation while the phone is off.
  An [earlier NXP change](https://github.com/NXPNFCProject/nfcandroid_nfc_hidlimpl/commit/970eed31b5efd4b5391230ce4e55beeef5f34a8f)
  replaced the ordinary close request for `A007` with `A08E`.
  Neither label specifies the electrical direction of G5. Either argument
  can take type 11 through the common reset path, which requests retained
  configuration and can attempt up to three sends before transport shutdown.

NXP's [parameter map](https://github.com/NXPNFCProject/nfcandroid_nfc_hidlimpl/blob/e6769bc7d459abc6482c0e0f612b0ca0094bd289/snxxx/halimpl/hal/phNxpNciHal_ext.cc#L1255-L1268)
distinguishes VEN configuration (`A007`) from phone-off card emulation
(`A08E`). It lists [GPIO configuration and value](https://github.com/NXPNFCProject/nfcandroid_nfc_hidlimpl/blob/e6769bc7d459abc6482c0e0f612b0ca0094bd289/snxxx/halimpl/hal/phNxpNciHal_ext.cc#L1322-L1337)
separately as `A10F` and `A165`. Neither archived SN100 profile sets those
parameters explicitly. The [GPIO3 output example](https://github.com/NXPNFCProject/nfcandroid_nfc_hidlimpl/blob/e6769bc7d459abc6482c0e0f612b0ca0094bd289/snxxx/halimpl/conf/SN220/gen-config-files/libnfc-nxp-SN220U_example.conf#L556-L573)
is for a different controller. G5's state on the SN100T remains unknown.

Opening the transport has its own `ENABLE_VEN_TOGGLE` check. With the
option set, it can request `NFC_SET_PWR` 0, wait 10 ms and request 1
before chip identification. Type 11 can skip the power sequence in
core recovery and proceed to KEEP_CONFIG and NCI 2.0 INIT. See the
[related NXP recovery path](https://android.googlesource.com/platform/hardware/nxp/nfc/%2B/5c4c40d081c4d36703fbaa72934f4150e1e47252/snxxx/halimpl/hal/phNxpNciHal.cc#1223).

Both commands still use a shared write helper. After a failed completion
it can retry ten times with 10 ms pauses. On the eleventh failure, with
transport context still present, it can request power selectors 1, 0, 1
with two 100 ms waits. It ignores the return values. Actual VEN changes
depend on the kernel's power votes. The one-second response timer and
optional second timer for a notification follow a complete write. They
give no recovery guarantee for a wake byte sent without its command.

These are static paths. We have no runtime trace showing which ran,
whether flash changed or which device drove G5. Keep the vendor
settings intact. The offline model omits vendor configuration,
flash operations, discovery and retries.

**Binding can already change the hardware.** In Linux 7.3.7,
`nxp_nci_i2c_probe` requests enable and optional firmware select with
`GPIOD_OUT_LOW`. With active-high VEN this drives GPIO 83 low. Even
changing the initial request to preserve direction would leave another
transition in `nxp_nci_probe`. The core sets cold mode on probe, close and
removal, and the I²C implementation drives enable low in cold mode.
Review those transitions, error cleanup and suspend before binding.
On SM8250, even a GPIO request with unchanged direction goes through
`msm_pinmux_request_gpio`, which can program the mux. A first Linux
transport trial should leave control pins untouched on probe, remove
and error paths. Separate observation from power control.

For Linux 7.3.7, `Documentation/devicetree/bindings/net/nfc/nxp,nci.yaml`
does not name SN100T or describe its clock request. The generic driver in
`drivers/nfc/nxp-nci/i2c.c` falls back to a rising edge for unspecified DT
interrupt flags. In `net/nfc/nci/core.c`, open and close both issue
`nci_reset_req`, which uses `NCI_RESET_TYPE_RESET_CONFIG`. Review both
paths before any hardware trial. The installed configuration builds the
NCI core as a module and leaves the NXP I²C transport disabled.

A pass only establishes a static baseline. The checker neither loads a
driver nor probes the bus. Controller identity, power sequencing, interrupt
behavior, slider coexistence and resume all need separate verification.

### Early pin samples on Linux 7.3.7

`early/sample.patch` is a diagnostic for a separate test kernel. The
production build does not include it. It inserts two observations into
`drivers/pinctrl/qcom/pinctrl-msm.c`. The first is immediately after
resource mapping and before pinctrl registration, reset setup and the IRQ
lookup. The second follows successful GPIO registration. If the wakeup
parent defers probe, the first sample survives and the successful sample
records its own attempt number. Both run after firmware. Neither requires
an NFC client or a change to a GPIO, clock or power vote.

The helper checks the machine and controller, the north tile resource
and the four group layouts before reading CTL and IO. It uses the same
read accessors as the GPIO debug listing. These are consecutive reads,
so the lines can change between them. No pointer to an earlier probe is
kept. Each record contains four CTL/IO pairs, in pin order 7, 83, 110,
111. Keep the records from one boot in capture order, starting each line
with `op8-nfc-v1` and omitting the kernel timestamp and device prefix.

```sh
python3 -B pkgs/oneplus8-nfc/early/test.py
python3 -B pkgs/oneplus8-nfc/early/decode.py "$records"
```

The test compiles the actual helper from the patch on the host and
simulates a deferred probe. The decoder uses CTL bits 5–2 for the full
selector and reports the input sample separately from the output latch.
It leaves `gpio_input` unknown for alternate functions, outputs and
eGPIO handoff. In the handoff case the other fields describe the local
TLMM register contents only. Reject incomplete, reordered or duplicate
records. Compare timestamps against kernel events in the same log.
A temporary USB boot takes a different firmware path from the unplugged
power-button start.

On one USB boot of project 19821, the first probe captured both samples.
The kernel logged `mapped` at 0.383177 s and `ready` at 0.384311 s,
before `/init` at 11.014530 s and the shared GENI I²C bus message at
15.115658 s. Both samples had identical register values.

| TLMM pin | CTL / IO (hex) | Full mux | Direction | Input | Output latch | Bias |
| --- | --- | --- | --- | --- | --- | --- |
| 83 (VEN) | `00000003 / 00000001` | 0 | Input | High | Low | Pull-up |
| 7, 110, 111 | `00000001 / 00000000` | 0 | Input | Low | Low | Pull-down |

VEN was already high before this driver registered the pin controller.
The low latch was inactive because output was disabled. The levels and
biases agree with the later readings after the unplugged start. These
samples cannot distinguish a pull-up from an external driver, establish
the supply voltage or show whether another device depends on VEN.
R2411 in the [board drawing](#board-drawing-and-shared-supplies) is
one possible source of this level in addition to the TLMM pull-up.

### Comparing firmware declarations with Linux samples

The [SM8250 reference](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/SocPkg/8250/Settings/TLMM/loader/TLMMChipset.xml#L7-L195)
lists 180 low-power settings. Both slots of both archived OnePlus phones
declare just 38 in the early XBL `tlmm_sleep` property. The first word
is 37, the last index. Of the four NFC pins only GPIO 7 has an entry.
Its [flags](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/SocPkg/Include/GPIODevCfg.h#L41-L50)
are 0x45, an input with a pull-down and bit 8 clear. The [reference
driver](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/SocPkg/Library/TLMMHWLib/GPIOSvcDevice.c#L166-L229)
records an inactive setting. It also requests active configuration if
bit 8 is set and the pin is free. GPIO 7 agrees with the observed bias,
but that agreement cannot tell us which stage set it.

For an offline comparison, supply only the little-endian uint32 sequence
of the verified `tlmm_sleep` property for DAL device 0x02000020. Include
the first word and exactly the declared entries. For the two archived
layouts the sequence occupies 156 bytes at file offset 0x67d34. Verify
the image against your own manifest and confirm the property and length
before using that offset. Keep the sequence and firmware private.

```sh
python3 -B pkgs/oneplus8-nfc/early/handoff.py "$sequence" "$records"
```

The tool validates every word, then reports only GPIOs 7, 83, 110 and 111
alongside the two samples from one Linux boot. A null `sleep` means the
sequence has no declaration for that pin. Leave it unknown. Do not
substitute entries from the reference table. In particular, the table
does not explain the high level on VEN or tell us whether G5 drives it.
The `ready` field refers to Linux GPIO registration only.

## Stock blank tag check

On project 19821, OxygenOS 13.1 detected a fresh blank NTAG 213 emulated
by a Flipper Zero. The [temporary reader](stock-reader/README.md) started
at zero and recorded exactly two detections and two link losses. The
operator confirmed that each loss followed moving the tag away.

| Presentation | Detected / removed totals | Time from discovery to observed loss |
| --- | --- | ---: |
| Unlocked | 1 / 1 | 2.697 s |
| After locking and unlocking | 2 / 2 | 3.331 s |

These intervals include time holding the tag. The reader paused for
13.237 s between trials. This checks recovery after a screen lock.
It does not measure RF latency or prove suspend, wake by tag, NDEF
reading, or Linux controller support.

An earlier reader using `NfcAdapter.ignore` saw duplicate discovery
after 273 ms and recorded no removal. Exclude this run. In
[Android 13 NFC service](https://android.googlesource.com/platform/packages/apps/Nfc/+/refs/heads/android13-release/src/com/android/nfc/NfcService.java#2670),
the reader path with `FLAG_READER_SKIP_NDEF_CHECK` returns before the
debounce check. This could explain the duplicate. The vendor service
was not traced. The successful version tracked the NFC-A link instead.
Both builds were removed. The published source adds further cleanup
on failed checks and was verified offline after this run.

After booting Linux again, the four TLMM readings matched the earlier
samples, both slider addresses were present, 0x28 was free and the BB3
prepare and enable counts were zero.

## Before a hardware trial

1. On stock, check only the live project and SoC revision, the shared bus
   rate properties, the NFC node, its bound driver and its wakeup setting.
   Check pin ownership and applied bias if exposed. Record inaccessible
   fields as unknown. Leave NFC in its existing state and the device node
   closed. No bus scans, register reads or tag traffic are needed.
2. On Linux, repeat the image check and confirm live slider ownership
   at both addresses, no client at 0x28 and no competing pin owners.
   Resolve shared enable ownership and clock requirements before taking
   control of any line. An unclaimed Linux pin alone cannot prove this.
3. Review normal startup, timeout, close and suspend with the IRQ polarity
   and configuration preservation checks below. Require a plan to confirm
   the slider still works through resume before enabling NFC.
4. After controller startup and shutdown are verified, use a blank
   synthetic tag for a separate discovery test. Compare an empty field,
   a single presentation and removal, then repeat after resume. Keep
   only detection status and latency. No identifier or payload is needed.

## Offline startup model

Run `python3 -B pkgs/oneplus8-nfc/test_startup.py` from the repository root.
The state machine accepts synthetic NCI 2.x replies only. It proposes a
reset requesting retained configuration, then INIT only after a successful
response and explicit confirmation that the controller kept its settings.
Only a completed INIT permits an explicit `finish`. This proposes one
more reset with retained configuration, without another INIT. No RF
discovery or routing follows. A confirmed reset says nothing about
power or ownership. Calling `close` at any stage ends the session without
a command. Closing or timing out never rearms a used session.

Supply a fresh sample of all six boolean inputs to `start`, to `finish`
and with **every** reply to `receive`. In a known-ready fixture set
`firmware_mode` and `shared_owner` to false. Set `power_ready`,
`clock_ready` and `l12a_held` to true. The last field means this
session holds its own continuous reference to the
[clock driver supply](#supply-for-the-bb3-output-driver). A ready
status sampled while another driver powers L12A is insufficient.
Set `irq_asserted` to false except immediately after a reset response,
when either boolean is allowed because the next notification may
already be pending. All other requirements still apply at that point.
Missing or ambiguous values reject the attempt before any proposed
command. A refused `start` consumes this handoff, even if a later sample
looks idle. Use a separate instance for each independent simulation.
The GPIO readings above are insufficient to construct such a fixture
from a live system.

Each reset response and notification share a five-second deadline.
INIT gets a separate five seconds. Call `expire` on a simulated timer even
if no interrupt arrives. Invalid input ends the attempt. These deadlines
mirror Linux `include/net/nfc/nci_core.h`. Packet layouts follow
`include/net/nfc/nci.h` and `net/nfc/nci/rsp.c`. The [NXP example in UM11495](https://www.mouser.com/pdfDocs/UM11495.pdf#page=53)
identifies manufacturer 0x04 and describes four bytes of manufacturer
information for the PN7160. It cannot specify the SN100 response.

### Checking the reset notification

The [OnePlus header](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/1d2678a3548f4825447f17b25a5cc1754c4cd1ae/drivers/nfc/nq-nci.h#L42-L53)
defines a 13-byte read and counts chip, ROM and firmware versions from
the end. Its [variant list](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/1d2678a3548f4825447f17b25a5cc1754c4cd1ae/drivers/nfc/nq-nci.h#L115-L123)
names 0xa3 and 0xa4 for SN100. The reference parser in `nq-nci.c` is
under `#if 0`. A read size alone cannot establish the actual length.

The archived OxygenOS library has a separate path for a command-triggered
reset notification. In `capability::processChipType` the NCI 2.x branch
maps ROM 0x01 at the third byte from the end to type 11 (`sn100T`).
The reset handler also attempts to publish the last three bytes as
`vendor.oplus.nfc.fw.version`. This omits the hardware byte. The archived
ODM's `/etc/nfc/nfc_fw_ref` assigns firmware labels `01_10_53` and
`01_10_57` to 19821 and 19855 respectively. Neither label establishes
what is installed or which firmware answered.

Both project profiles name `libsn100u_fw.so` but set `NXP_FW_TYPE` to 2.
In the archived 64-bit NXP HAL, type 2 selects the binary loader.
The SN100T feature path builds `/data/vendor/nfc/sn100u.bin`. The
loader reads the minor and major version at offsets 4 and 5. The
two matching ODM binaries give hexadecimal versions 10.53 and 10.57.
The library contains a different download sequence (10.34). Type 1
selects the library path and is the initial default before configuration.
No observation here establishes which file was staged, read or applied.
Keep these files out of the Linux startup path.

For a conservative offline comparison, both models accept only NCI 2.x
reset notifications with a retained configuration, manufacturer 0x04,
four or five manufacturer bytes, one of the two chip values and ROM
0x01. The optional leading byte is opaque. A different manufacturer,
chip or ROM stops startup before the next wake and INIT. Confirmation
of an explicit finish requires the same complete reset body, including
the firmware bytes. These are candidate formats for simulation. A live
reply could require revisiting them. Never infer a particular chip from
the cached Android identifier, and never issue extra commands to resolve
an unexpected reply.

## Linux address check

From this directory, `pkgs.callPackage ./transport { inherit kernel; }`
takes the exact phone kernel as its build input.
It is separate from the phone configuration. It rebuilds the module kit
using that kernel's flags and checks the configuration, exported symbols,
module version and undefined ELF symbols. Its Nix output contains the
address observer, the combined diagnostic and their build evidence.
Neither is part of the installed phone configuration.

The observer refuses insertion unless explicitly armed. On the expected
GENI adapter it checks that the slider owns 0x18 and has its companion
dummy client at 0x19. It registers a temporary dummy client at 0x28,
checks all three, unregisters it and checks the slider clients again
before returning. A successful insertion exposes `completed=Y` until
unload. Registration may wake the adapter or emit device events. These
checks take snapshots of Linux ownership. They cannot exclude raw I²C
access or a concurrent administrative rebind. Use an idle system with
those other users excluded.

On one project 19821 phone running Linux 7.3.7 the reservation and
release succeeded. The driver links, slider input axis, pin ownership,
four pin readings and kernel taint were unchanged after unload. All
three slider positions still worked. The observer sent no NFC traffic.
Reserving an address cannot establish that a chip acknowledges it.

## Candidate NFC reference clock

[Qualcomm’s PM8150 and PM8250 pin table](https://static6.arrow.com/aropdfconversion/1553f37b2d172b7f7dc67f2cd33df2ccc7b9508e/prb-5165.pdf#page=11)
lists pad 60 as `LN_BB_CLK3` for NFC. It lists a separate NFC sleep clock on
GPIO 03. The [board drawing](#board-drawing-and-shared-supplies) uses
pad 60 and grounds the controller's 32 kHz input. Any gating by CLKREQ
and delivery of the reference clock at the controller remain unverified.

The Linux 7.3.7 SM8250 clock table in `drivers/clk/qcom/clk-rpmh.c`
maps the two BB3 consumers to `lnbclka3` at half the XO rate. On the
tested board XO is 38.4 MHz, and the command database reports a VRM
base of 0x42900. Trace the **enable** address at 0x42904. Filtering on
the base alone misses the active requests. The calculated rate and
the clock summary's hardware enable column cannot establish electrical
state. This provider has no hardware status callback.

The independent development package
`pkgs.callPackage ./clock { inherit kernel; }` targets the same exact
kernel as the address check. The package tests the real module source
against a simulated clock provider and checks the final ARM imports.
The clock-only module `oneplus8_nfc_clock.ko` has no I²C, GPIO, IRQ,
regulator, clock rate change or raw register operations. The separate
[supply check](#independent-l12a-request-around-bb3) has its own import
list. Neither module is included in the phone configuration.

On an idle system with both BB3 consumers unused, an explicitly armed
insertion briefly requests `RPMH_LN_BB_CLK3_A` through the common clock
framework. The provider updates its wake cache and issues an active
request. It makes no sleep request. The test checks preparation, sleeps
about 100 ms and drops its own reference before insertion completes.
The software checks are snapshots. Other clock users can still race
them. A successful insertion cannot certify the asynchronous release.

Check both `rpmh_send_msg` and `rpmh_tx_done` for the enable address,
the matching channels and the on and off values. A transfer completion
records progress at the resource controller. It contains no reading
from the NFC chip. After unload check both clock counts, kernel warnings,
the four pins and slider state. A failed request may leave cached state
behind. Treat any missing completion, warning or residual vote as
unresolved and stop before another attempt.

On a project 19821 phone running Linux 7.3.7 the two active requests
were 100.742 ms apart. The matching transmit completions followed the
on and off requests by 486 µs and 22 µs respectively. Both preparation
and enable counts returned to zero. The four pin readings, slider axis,
driver bindings and kernel taint matched the pre-test snapshot after
unload. This establishes the Linux vote path only. Leave `clock_ready`
false until the board connection and power sequence are verified.

## PM8150 readback

The archived OnePlus XBL PMIC driver enumerates clocks in peripheral
order. At SID 0, the PM8150 type and subtype at 0x0104 and 0x0105 are
0x51 and 0x1e. Offsets +4 and +5 identify three consecutive LN clock
blocks (0x06, 0x08) at 0x5100, 0x5200 and 0x5300. The next block at
0x5400 is RF (0x06, 0x09). On the third LN block the firmware reads
software enable at 0x5346 and settled status at 0x5308, both at bit 7.

On project 19821 an independent observer bracketed each register pair
with the active-only enable count. The two RPMh requests were 103.500 ms
apart. The corresponding completions took 491 µs and 17 µs. There were
no recorded trace drops. After unload both clock counts returned to zero
and the pins, slider and kernel taint matched their original values.

| Sample | Active-only count | Enable | Settled |
| --- | ---: | ---: | ---: |
| Before | 0 | 0 | 0 |
| First and second samples during the request | 1 | 1 | 1 |
| Both samples after release | 0 | 0 | 0 |

This confirms control at the PMIC. It gives no frequency measurement
or proof that the clock reaches the NFC chip. The samples do not measure
time to settle.

`pm8150.py` reproduces the checks separately from the module. It requires
the verified Linux 7.3.7 board, SPMI driver and contiguous 16-bit address
layout with one byte per register. Each positioned read requests one
nine-byte debugfs record. An unavailable value, misaligned address or
unexpected identity stops the check. See `drivers/base/regmap/regmap-debugfs.c`
and `drivers/mfd/qcom-spmi-pmic.c` in that kernel. Verify the exact kernel
and idle owners separately before relying on the layout.

- `idle` requires both enable counts and status flags to be zero.
- `bb3-control` reads the revision and pin-control setting twice while
  idle. It rejects changes, active status and slow samples.
- `l12a` checks the [BB3 output supply](#supply-for-the-bb3-output-driver) while the clock is idle.
- `gpio3` reports PM8150 GPIO 3's enable, direction and output source.
- `observe-bb3` prints `ready` after the idle check, then waits up to
  1.5 seconds per transition for an independently controlled vote.
  It checks both consumers around each pair of reads, rejects a sample
  lasting 20 ms or more and requires the five phases above. It cannot
  identify the voter. Check the matching RPMh trace and release even if
  the observer fails. The reader never inserts or removes a module.

The four idle modes were checked on the same phone. The timed mode
adds stricter checks to the original observer and has been tested with a
simulated vote. Run `python3 -B pkgs/oneplus8-nfc/test_pm8150.py` on the
host without any hardware.

### BB3 pin control

The archived OnePlus PMIC driver and Qualcomm's [clock status routine](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/Library/PmicLib/drivers/clk/src/pm_clk.c#L261-L288)
agree on the revision test. Use the BB3 peripheral's own revision at
0x5301. For revisions below 4, bit 0 of 0x5346 reports pin control.
For revision 4 or later the bit moves to 0x534a. Software enable
remains bit 7 of 0x5346. See the [register layout](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/Library/PmicLib/drivers/clk/src/pm_clk_driver.h#L46-L60)
and [PM8150 clock outputs, section 3.11.3.1](https://static6.arrow.com/aropdfconversion/1553f37b2d172b7f7dc67f2cd33df2ccc7b9508e/prb-5165.pdf#page=47).

On project 19821 with Linux 7.3.7 both samples gave revision 5 and pin
control disabled. The clock counts, software enable and settled status
were zero. This supports an internal enable path. The reading describes
only the idle PMIC configuration. It cannot establish the state during
a vote, a waveform at H6, or what the NFC controller does with CLKREQ.
Do not change a GPIO or set `clock_ready` on this evidence alone.

### Clock requests from the bootloader

The [Kona configuration table](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/SocPkg/8250/Settings/PMIC/pm_pvc_config.c#L82-L140)
names the NFC request `LNBBCLK3_PC`. The [SPMI configuration code](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/Library/SPMILib/src/core/hal/hoya/SpmiBusCfg.c#L632-L710)
describes how input edges select PMIC writes. The [QRB5165 design guide,
Table 4-6](https://www.scribd.com/document/898456250/80-PV086-5P-REV-AA-QRB5165-Hardware-Design-Guide)
associates MGPI1 with GPIO 7 for NFC on a related platform. That fits
the OnePlus drawing's CLKREQ on TLMM 7. The pin assignment still needs
confirmation on the phone.

In four archived XBL images covering both slots of two phones, the
`/pmic/target` properties 0x89–0x8c select the PVC and MGPI arrays and
their counts. MGPI1 uses source mux 0. Both edges target PVC port 4,
index 1, at SID 0 address 0x0967. The rising edge selects 1 and the
falling edge selects 0. The successful setup path calls both enable
routines. The conditional override we found selects MGPI4.

All four PSI2 images contain an exact match for the 1,024 words of the
[PM8150 boot sequencer reference](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/Library/PmicLib/target/sdm8250_pm855_pm855b/psi/pm_config_target_pbs_ram.c#L540-L558).
Using zero-based indices, word 481 contains the 0x0967 address pattern.
Words 490 and 492 contain 0x5349. The low halves of words 930 and 483
match the addresses of words 481 and 492 respectively.

This suggests a request path through the sequencer, separate from
direct pin control at 0x534a and the Linux software vote at 0x5346.
The word matches alone cannot establish instruction semantics, execution,
retention after handoff or a waveform at H6. Keep `clock_ready` false
until delivery is independently established.

There is also evidence of a shared clock dependency. In the
[adjacent sequences](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/Library/PmicLib/target/sdm8250_pm855_pm855b/psi/pm_config_target_pbs_ram.c#L507-L581),
three paths use masks 1, 2 and 4 with the same address patterns for
SID 0 at 0xb0be and SID 6 at 0x5749. The middle path is consistent with
bit 0 at 0x0967 selecting 0xc0 or 0x00 at 0x5349. This interpretation
is provisional. The [clock register map](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/Library/PmicLib/drivers/clk/src/pm_clk_driver.h#L49-L60)
does not define offset 0x49. Avoid direct writes that could interfere
with another clock user.

### Upstream reference clock

The board drawing, pages 51 and 39, connects U6802 (PMK8002) pad 9
through `PM_CLK_IN` to U5601 pad 1 (`XTAL_IN_1`). The
[PMK8002 pin table](https://static6.arrow.com/aropdfconversion/3e8f3b006869ed0fc76182322ea1a67ede5d4929/pmk-8002.pdf#page=7)
allows pad 9 to serve as a 38.4 MHz RFCLK4 output or as an enable
input. Pad 10 has a separate 19.2 MHz output. The drawing routes
that output to SDX55M. Follow U5601 pad 60 for the NFC reference.

The [Kona arbiter table](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/SocPkg/8250/Settings/PMIC/pm_spmi_config.c#L348-L352)
identifies SID 6 block 0x57 as RF_CLK4. This makes an upstream clock
request a plausible explanation for the shared 0x5749 sequence.
The archived initialization records for the two clock blocks touch
0x574c and 0x534c. They do not define the meaning of offset 0x49.

The [OnePlus Kona clock provider](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/1d2678a3548f4825447f17b25a5cc1754c4cd1ae/drivers/clk/qcom/clk-rpmh.c#L251-L276)
and its [binding indices](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/1d2678a3548f4825447f17b25a5cc1754c4cd1ae/include/dt-bindings/clock/qcom%2Crpmh.h#L8-L26)
agree with both archived kernels. Resolve each pair in its own
provider. The second entry in each pair is active-only.

| Resource | OxygenOS Kona indices | Linux 7.3.7 SM8250 indices |
| --- | --- | --- |
| BB2 | 4, 5 | 2, 3 |
| BB3 | 6, 7 | 4, 5 |
| RF1 | 8, 9 | 6, 7 |
| CLKD4 | 16, 17 | Absent |

The stock objects give BB3 and optional CLKD4 the same parent
(`xo_board`), with dividers 2 and 1 respectively. The saved command
databases list `lnbclka3` at 0x42900 and two identical `rfclkd4`
entries at 0x40600. The stock objects use offset 4 for both. The
earlier Linux trace filtered on 0x42904, so it cannot establish
activity at 0x40604. The resource names and rates alone do not prove
which pad a request controls. No evidence here justifies a second
software vote or establishes delivery at H6.

### Shared parent in the always-on processor

For the reviewed host AOP build `AOP.HO.2.0-00194`, the normal power
management path groups BB3 with four other clocks under RF_CLK4.
Linux can request BB3 alone. Leave the shared parent to the firmware.

| PMIC clock slot | Resource | Command DB base | Enable request |
| --- | --- | --- | --- |
| D7, parent | `rfclkd4` | 0x40600 | 0x40604 |
| A1 | `lnbclka1` (also `vrm.xob`) | 0x42700 | 0x42704 |
| A2 | `lnbclka2` | 0x42800 | 0x42804 |
| A3, NFC | `lnbclka3` | 0x42900 | 0x42904 |
| A4 | `rfclka1` | 0x42a00 | 0x42a04 |
| A6 | `rfclka3` | 0x42b00 | 0x42b04 |

At AOP address 0x8081926c the registration routine uses properties
0x11–0x13. Configurations start at index zero. Names and dependencies
start at one. A3 points to D7 and D7 lists A3 third. A5 is disabled.
The [older Qualcomm table definitions](https://github.com/Rivko/android-firmware-qti-sdm670/blob/20bb8ae36c93fc16bbadda0e0a83f930c0c8a271/aop_proc/core/pmic/pm/vrm/inc/pm_vrm.h#L42-L55)
help identify the pointers. This build uses 16-byte dependency rows.
Check the recognized-PMIC path. The alternate path for an unknown
PMIC at index zero can clear the dependency flag.

The allocator at 0x3508 can publish the same parent during both passes.
The two `rfclkd4` rows resolve to one resource ID, 6. BB3 has ID 41.
These IDs are distinct from PMIC slots and Linux clock indices.

To check the tables, supply the **203,372-byte host AOP ELF** from
your own archive, excluding partition padding, and the saved Linux
`cmd-db` text dump. The checker requires the reviewed ELF digest.
Keep both inputs outside the repository.

```sh
export PYTHONPATH=pkgs/oneplus8-input-discovery
python3 -B pkgs/oneplus8-nfc/test_stock_clock.py
python3 -B pkgs/oneplus8-nfc/stock_clock.py "$host_elf" "$cmd_db"
```

The checker reads data only. A separate offline replay of the Thumb
routines used the database's starting IDs, synthetic requests and
simulated status. For all 1,024 transitions between the 32 binary
request sets, the handler at 0x38e4 took the maximum child enable.
With both parent minimums zero, it prepared an enable on the first
request and a disable on the last release. Dropping BB3 while another
child remained active never produced a disable. For each of the 31
first requests with parent status initially low, the completion path
at 0x4194 waited for the matching parent and a high status.

The replay stopped at the command and acknowledgement interfaces.
It cannot show which path ran on a phone, measure timing, explain the
sequencer's separate +0x49 operations or confirm delivery at H6. Keep
`clock_ready` false. A Linux trace of the application processor alone
cannot see a command issued by the AOP.

### Supply for the BB3 output driver

The board drawing labels L12A as the supply for the baseband clock
driver. Requesting BB3 alone leaves a gap in the power sequence.
A future NFC owner should take a normal shared regulator reference to
L12A before preparing BB3, then release the clock before dropping its
own regulator reference. Preserve USB's reference on every error path.
Do not change the voltage, force either rail on or cycle a shared rail.

**Regulator dependencies.** The host AOP selector at 0x148f4 supplies
separate SMPS and LDO tables. The 32-byte regulator configurations use
zero-based indices. Names and dependencies use one-based indices.
The checker above follows both directions of the relationship.

| Resource | Command DB base | Parent | Range in mV | Minimum enable bit |
| --- | --- | --- | --- | --- |
| `smpa4` | 0x40000 | Separate from S5A | 1800 | 1 |
| `smpa5` | 0x40100 | Root of this regulator group | 1824–2040 | 0 |
| `ldoa12` | 0x42300 | `smpa5` | 1800 | 0 |

A12 is the second of four children, between A7 and A14, followed by A15.
The registration path extracts bit 5 at 0x80818e6a. At 0x8081902a it
records the initial software enable separately. A zero minimum permits
an enable request to be released. Other voters can still hold it.
The fixed 1800 mV setting alone says nothing about enable state.

The offline replay repeated the dependency check with both groups
registered and the other parents represented by reserved IDs. With
synthetic enable requests and zero external minimums, 2,048 transitions
of BB3 and L12A across all peer combinations and 4,608 single flips
produced independent parent requests. Another 930 cases checked both
orders of simulated parent completion. Completing the clock parent
never acknowledged a regulator request. This tests the dependency
handler in isolation. Linux also constrains S5A to stay on.

**Differences between the systems.** All six distinct archived
OxygenOS trees give the two USB PHYs the regular L12A supply and
`qcom,limits-dcvs` its active-only supply. Both stock kernels contain
the [current-sensing reference setup](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/1d2678a3548f4825447f17b25a5cc1754c4cd1ae/drivers/thermal/qcom/msm_lmh_dcvs.c#L481-L531).
Its successful path requests 1.8 V and a 20 mA load, then enables
the regulator. The actual current may differ from that load.
The [set mask](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/1d2678a3548f4825447f17b25a5cc1754c4cd1ae/include/dt-bindings/regulator/qcom%2Crpmh-regulator-levels.h#L28-L34)
is 1 for the active-only handle and 3 for the USB handle. These
references do not prove that the stock drivers were bound at any
particular instant.

In the six Linux images only the USB PHY at 0x88e3000 references
L12A. In 45 earlier suspend traces the Linux L12A disable and enable
completed inside the USB driver suspend and resume callbacks. Thirteen
RPMh reports showed a cached wake value of zero for 0x42304 and no
sleep value. Those entries were **skipped** by the flush. Neither
observation establishes the voltage or status during sleep.

**Read-only awake check.** On the verified Linux 7.3.7 system, use
`pm8150.py l12a` with BB3 idle. The reader checks the primary PMIC
and checks the [secondary SPMI address](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/SocPkg/8250/Settings/PMIC/pm_spmi_config.c#L244-L250)
independently. SID 1 block 0x4b must report type 4 and subtype 0x72.
The reader samples the software enable at 0x4b46, the raw pin settings
at 0x4b47 and the [ready flag](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/Library/PmicLib/drivers/pwr/src/pm_pwr_alg.c#L502-L549)
at 0x4b08 twice, bracketed by idle BB3 samples. It rejects changes
in the reported fields and windows of 20 ms or longer.

On project 19821 with USB active, software enable and ready both read
1. The raw pin settings read 0x80, also present in the archived PMIC
initialization tables. The [pin control routines](https://github.com/fwonly123/BOOT.XF.3.3/blob/14015190ef769fdbc84bc0929994a04aff48e63a/QcomPkg/Library/PmicLib/drivers/pwr/src/pm_pwr_alg.c#L191-L234)
use the low nibble for enable selection and the high nibble for mode.
Do not count bit 7 of 0x4b47 as an enable vote. This check cannot
confirm physical clock delivery at H6 or resolve the shared VEN pin.

### USB as the last Linux user of L12A

On project 19821 with Linux 7.3.7, unplugging the cable dropped the
USB runtime usage count from two to one. The device role stayed active
with power control set to `on`. The USB PHY kept one L12A user even
after several minutes on battery. Cable presence alone cannot tell a
driver whether it owns the last request.

With the port empty, a separate temporary USB runtime suspend lasted
943 ms. The phone stayed awake. The USB driver logged
`HS-PHY not in L2` once. The controller returned to active with its
original policy. This test leaves that warning unresolved.

| Sample | USB state | L12A users | PMIC software enable | PMIC ready |
| --- | --- | ---: | ---: | ---: |
| Before | Active | 1 | 1 | 1 |
| Suspended | Suspended | 0 | 0 | 1 |
| Held | Suspended | 0 | 0 | 1 |
| Resumed | Active | 1 | 1 | 1 |
| After | Active | 1 | 1 | 1 |

The disable request at 0x42304 used message ID 0x10008. The regulator
completion event came 5 µs after submission and the local transmit
completion came 9 µs later. There was no response request on disable.
Enable used 0x10108 and its transmit completion followed after 67 µs.
In `drivers/regulator/qcom-rpmh-regulator.c`, the driver caches its
enable request. The PMIC readings came separately from SID 1. The two
suspended samples began about 197 and 923 ms after the disable transmit
completion. The pin setting remained 0x80 and both BB3 flags stayed low
in all five samples. No active BB3 writes appeared.

The two ready readings cannot establish the rail voltage, or whether
it fell and recovered between readings. Linux relinquished its last
request. A future NFC consumer still needs its own reference and must
confirm BB3 shutdown before releasing it. Keep the existing USB hold
for clock tests. This measurement exercised USB alone.

#### Replay the USB measurement offline

From this directory, run the following on a stopped capture.

```sh
python3 -B test_usb_rail.py
python3 -B check_usb_rail.py --samples usb.json < usb.trace
```

Use the two header lines from the [clock sample check](#align-the-independent-samples-with-both-clock-replies)
and one `seconds.microseconds: event: fields` line per event, omitting
process and CPU prefixes. Verify the filters separately. Include
`rpm_suspend` and `rpm_resume` for `a600000.usb`, the start and
completion events for regulator disable and enable on `vreg_l12a_1p8`,
and the apps RSC active sends and transmit completions for both 0x42304
and 0x42904. Require all 24 loss counters to be zero.

The [synthetic fixture](test_usb_rail.py) shows the five JSON objects
in capture order. Bracket the PMIC reader with matching USB and
regulator states and monotonic timestamps. Each full interval must fit
inside its phase, including the sysfs reads outside the reader's own
20 ms limit. This replay accepts either ready
bit while suspended and reports both values. It rejects an unfinished
asynchronous suspend, extra clock traffic, and a missing or mismatched
transmit completion. The sign of `disable_complete_minus_tx_done_us`
indicates which trace event came first. A negative value means the
regulator completion event came first.

### Holding L12A while USB sleeps

The [offline handoff](release/handoff.h) tests whether a separate
regulator consumer can keep L12A requested while the USB controller
sleeps. The table shows the expected sequence in a simulation. The
[USB measurements](#usb-as-the-last-linux-user-of-l12a) and
[clock test](#independent-l12a-request-around-bb3) ran separately
on hardware.

| Stage | Runtime USB | PHY references | NFC references | L12A users |
| --- | --- | ---: | ---: | ---: |
| Before | Active | 1 | 0 | 1 |
| Take the shared reference | Active | 1 | 1 | 2 |
| Observe the sole reference | Suspended | 0 | 1 | 1 |
| USB returns | Active | 1 | 1 | 2 |
| Return the shared reference | Active | 1 | 0 | 1 |

Both transitions require the original USB power policy, a temporary
runtime PM reference and the actual enabled PHY consumer. The middle
sample requires quiet runtime suspension with zero USB users. Each step
checks the two consumer handles and their counts under the regulator
mutex. An unrelated user, additional load, deferred disable or coupled
rail invalidates the result. No lock or USB runtime reference spans the
wait for a power policy change.

In this pinned regulator core the two count changes cannot reach the
provider or a parent. A late final disable could otherwise leave Linux
counting a user after the rail went off. There is no independent first
enable or last disable here. Hardware voltage remains unknown.

The caller must pin the validated devices, keep a single private handle,
serialize the steps, prove BB3 idle independently and always attempt
cleanup. The deadline bounds admission and observation. Cleanup can
still return a shared reference after expiry, with the test marked
incomplete. If USB is still absent or BB3 shutdown is uncertain on the
final attempt, retain the references until reboot. No live caller,
timer or power policy change is included. Keep the existing USB hold
for every BB3 clock test.

Run the [replay](release/test_handoff.py) from the repository root with
the Linux 7.3.7 kernel source. It compiles the regulator count functions
and runtime PM eligibility checks from that tree. USB state, locking
and timing are simulated. Any provider call aborts the test.

```sh
python3 -B pkgs/oneplus8-nfc/release/test_handoff.py "$kernel_source"
```

### Independent L12A request around BB3

The development package also builds `oneplus8_nfc_supply.ko` for the
verified 7.3.7 kernel. This is an explicitly armed, single-use check
with USB **already active**. It takes no voltage, load or mode settings
and performs no I²C, GPIO, RF or NFC controller operations. It cannot
test a cold rail start, suspend or the shared enable line.

The module checks the board, command database, USB PHY lookup by name,
supply phandles, constraints and bound drivers. It excludes system
sleep and holds the active USB controller with runtime PM. A separate
root device looks up the PHY's L12A phandle so its regulator handle and
sysfs link are distinct from USB's. It checks for an enabled 1.8 V
supply, adds one consumer request, runs the existing 500 ms BB3 test,
then drops the clock request before releasing the regulator. The clock
driver sends the off command asynchronously. Software ordering alone
cannot establish when the PMIC acted.

Start the read-only `pm8150.py observe-supply` before the separate
insertion. The reader reports ready after its idle sample. It expects
a transition within 1.5 seconds, samples twice during the request and
twice after it. Require the following evidence together.

- The L12A user count goes from one to two and back to one. The USB
  link stays intact and the second link exists only during the request.
- Each pair of L12A readings agrees, bracketed by matching BB3 state.
  L12A remains enabled and ready with the original pin settings.
- An isolated RPMh trace shows matching BB3 on and off transfers and
  completions at 0x42904 with no dropped events. With the USB user
  active, expect no enable traffic for L12A at 0x42304.
- Check the exact module identity, `completed=Y`, `release_failed=N`
  and zero module references before removal. Recheck USB, both clocks,
  the existing slider and pin state afterward.

Insertion status alone is insufficient. In this kernel a regulator
disable error can occur on either side of the consumer count change.
If release fails, the module keeps the handle and consumer, pins
itself and reports `completed=N` and `release_failed=Y`. Stop the
experiment and arrange a normal reboot. Never retry the decrement,
force the supply off or force module removal. The host tests cover
both failure paths without injecting faults into a phone.

For a supply-only check, filter the apps RSC events described
[below](#address-reservation-with-a-clock-request) to **both** 0x42904
and 0x42304. Omit the I²C events. Run `python3 -B check_window.py --supply`
on the stopped trace with its loss header. This mode expects 24 counters
on the eight-core target. It rejects extra transfers, including L12A
enable or disable requests. Confirm the filters separately, since a
trace cannot show which events were excluded. Both 500 ms checks expect
single-command BB3 writes with message IDs 0x10108 on and 0x10008 off.

On project 19821 with Linux 7.3.7 and USB active, the five samples
showed L12A user counts **1, 2, 2, 1, 1**. The USB link remained
present. Both BB3 flags were **0, 1, 1, 0, 0**. L12A stayed enabled
and ready at each sample. The software requests were 505.172 ms apart.
The corresponding transmit completions followed by 489 µs and 196 µs,
with zero trace losses and no active L12A enable-address traffic.
The module released its reference and unloaded. Both clocks, USB
bindings, four pins and the slider axis matched the baseline afterward.

Keep the USB hold in this diagnostic. Linux 7.3.7 sends the last BB3
off request asynchronously and `clk_rpmh_unprepare` has no error return.
The RPMh driver checks pending requests by resource. BB3 and L12A have
different VRM addresses, so the last regulator release can be submitted
before the clock transfer completes. This was possible in an offline
replay of the driver functions with a delayed clock completion. The
live test kept the supply in use throughout. Its timing is no bound on
future completions or evidence of electrical ordering. Before testing
a last-user release, require confirmed clock shutdown, handle concurrent
clock users and retain the supply on an ambiguous result.

### Confirming BB3 shutdown with USB active

The [release experiment](release/) targets the 7.3.7 kernel above.
Keep the patches confined to a separately verified temporary kernel.
They reserve both BB3 clocks for the entire boot, even if the test
never runs. This blocks the earlier clock diagnostics. The built-in
test requests one 100 ms pulse while USB holds L12A. It leaves the
NFC controller and pins alone.

#### Manual trigger and status

On `oneplus,instantnoodle`, the [trigger](release/trigger.h) registers
`op8-bb3-v1` at the debugfs root with mode `0600` only for a trial
boot. The saved command line must contain exactly one `op8.bb3=1`
and one `androidboot.slot_suffix=_a`. Use simple unquoted arguments
separated by spaces or tabs. A `mobile-nixos.generation=` argument
or a standalone `--` disables the interface. Verify the image and
slot independently before use. Boot and status reads never queue work.

The only command is `OP8_PULSE` (`_IO('N', 0xe3)`) with argument zero.
The ioctl requires a writable descriptor, `CAP_SYS_ADMIN`, the trial
command line and a running system. The first valid caller consumes
the only attempt for this boot, even if queueing or setup fails.
Further valid submissions return `-EBUSY`. A zero return means the
worker was queued. Read its result separately.

For each observation, reopen the file and read the complete line in
one call with a 64-byte buffer. Each read takes a fresh snapshot.
The fields are `op8-bb3-v1 <state> <result> <retained>`. The result
is zero until completion and gives a negative errno on failure.

| State | Retained | Meaning |
| --- | --- | --- |
| `idle` | 0 | The attempt is available. |
| `running` | 0 | Work is queued or in progress. Resource ownership is still provisional. |
| `success` | 0 | Both replies, PMIC checks and release passed. Check the independent evidence below. |
| `failed` | 0 | The attempt ended without retained dependencies. Queue refusal reports `-EIO`. |
| `retained` | 1 | The owner kept dependencies after an uncertain outcome. Keep USB connected and reboot normally. |

The last three states are terminal. Closing the file or ending an
observer's wait cannot cancel the worker or make another attempt safe.

#### Clock ownership and release

The experiment reserves the regular and active-only BB3 names before
each clock is registered on this board. This prevents a second
consumer from silently sharing a prepare count. The owner takes a
separate reference to the fixed XO parent. The leaf prepare count
cannot indicate the state of this private vote.

The reservation also covers writes through the Apps RSC. The
command database compares the resource address, including all 16
offsets in the BB3 VRM block. Reject ordinary synchronous, asynchronous,
batch and control writes before they can change the cache or submit a
command. Keep reads and unrelated resources available. The private
path accepts only the clock provider's single active on or off command.
This exclusion covers the patched Linux paths on this controller.
It cannot exclude another processor or firmware.

The nonfreezable worker runs outside the trigger lock. It tries to
acquire `system_transition_mutex` without waiting, then rechecks that
the system is running. It checks the exact device tree and command
database and tries to lock the bound RSC, clock provider,
regulator bank, USB controller and USB PHY. It pins the PHY module
and requires the other drivers to be built in. It refuses a removable
XO provider. Keep the USB controller active without waking an idle
one. Take a runtime PM reference on the RSC to prevent normal cluster
power-off between commands. Refuse a missing power domain or disabled
RSC runtime PM. Use a separate consumer for the PHY's vdda18 supply.

With those checks complete, the owner runs the following sequence.

1. Require the expected idle clock pair, a powered 1.8 V supply and
   an idle PM8150 BB3 block. Check the SPMI driver binding, PMIC
   identity, block revision and pin control before using the flags.
2. Hold the XO parent and a dedicated regulator reference. Try once
   for an active command slot. Leave wake slots alone. Update the
   cached wake value only after admission. No sleep vote is added.
3. Require a response on both writes to 0x42904. The expected
   message ID is **0x10108** in both directions. Wait outside the
   clock locks. Each request has its own permanent completion so an
   interrupt after timeout can never satisfy the other wait.
4. After each completion require two consecutive pairs of enable
   and settled flags with the expected value. Request a 100–200 µs
   sleep between samples. Hold the confirmed on state for 100 ms.
   Only a confirmed off transition permits the regulator release.
5. Drop the regulator vote, release the XO parent and check that
   L12A is still enabled at 1.8 V for USB. A failed check leaves the
   supply handle and dependencies in place until reboot. Never retry
   a failed disable. Its error can occur before or after the core
   decrements the count, so a retained handle cannot prove continued
   power.

The 250 ms start window begins at submission. The worker checks it
before setup, before taking the regulator vote and just before the
BB3 on request. If the last check fails, the owner retains the vote
and its dependencies until reboot. Once the on request starts, the
start deadline no longer applies to the off path.

Each clock request and reply share a 20 ms acceptance window. Each
PMIC transition gets its own 20 ms window. These checks reject late
results. Scheduling, low-level register polling and lock acquisition
can take longer. The physical output at H6 needs independent verification.

Release the handles in reverse order on a clean result or a safe
setup failure. If the result is uncertain, keep the dependencies,
runtime PM references and a suspend veto until reboot. Return all
task-owned locks in either case. A late interrupt only signals its
permanent completion. It cannot restart cleanup or reuse the owner.

Driver locks cover the transaction. References do not prevent forced
unbind after the locks are dropped. The suspend veto does not block
shutdown. Keep the platform static, exclude concurrent driver changes
and reboot normally after any ambiguous result.

#### Offline checks

Run the host checks with the matching kernel source tree. The
replay patches temporary copies and exercises the actual command
encoder, cache, submission, completion and clock callbacks with
simulated hardware. The normal NFC preflight also runs the PMIC,
owner, board topology and resource lifetime fault cases. It checks
deadline expiry at each stage and exercises the trigger with eight
concurrent callers, invalid inputs, repeated reads, queue refusal and
all three terminal outcomes.

```sh
python3 -B pkgs/oneplus8-nfc/release/test_transport.py "$kernel_source"
nix build --no-link .#checks.x86_64-linux.nfc-preflight
```

For the native ARM object check use the same exact kernel package
as the [independent supply test](#independent-l12a-request-around-bb3)
and call `pkgs.callPackage ./pkgs/oneplus8-nfc/release { inherit kernel; }`.
The derivation verifies the kernel configuration, links the three
modified objects and checks the trigger, worker and transport symbols.
The ARM64 output keeps the clock experiment in `release.o` and the
regulator core with its local handoff helper in a separate `handoff.o`.
Neither object provides a running handoff test. A boot image requires
a separate build and review.

#### Align the independent samples with both clock replies

Before submitting the command, recheck the driver bindings, cluster
domain, RSC runtime PM, active USB path and independent USB supply
user in the verified temporary boot. Keep USB active
throughout. The regulator API can report cached state. Independently
sample L12A enable and ready, the USB consumer and a 1 → 2 → 1 user
count. Check both BB3 flags and the filtered trace timing. Allow
queued idle work to settle before comparing runtime usage counts.
Defer removal of the last supply user.

The release experiment requests BB3 directly. Both common clock
enable counts must stay at zero. The older `observe-supply` reader
uses an enable count to find the active window and would miss this
vote. The separate read-only `pm8150.py observe-release` mode waits
for the PMIC enable and settled bits instead. It checks revision 5
and the idle pin control setting before printing `ready`. It never
triggers a vote. Run it only with the verified diagnostic kernel.

Use the same isolated trace filters for both enable addresses as in
the supply check. Select and verify the **mono** trace clock before
capture. Start the reader first and wait for its ready line before
the separate trigger. Save the subsequent JSON array alone as
`samples.json`. Stop tracing before collecting per-CPU loss counters.
The trace file must begin with these two lines, derived from the
actual counters and selected clock in that instance.

```text
# drop counters 24 total 0
# trace_clock mono
```

```sh
python3 -B pkgs/oneplus8-nfc/check_window.py --confirmed-off --samples samples.json < capture.trace
```

Use samples and events from the same run. Expect only BB3 traffic on
active channels 0 or 1, both replies under 20 ms and 100 ms to under
one second between the on completion and off request. The checker
requires five ordered intervals on the monotonic clock. One must
finish before the first request, two must fit wholly between the
first reply and the second request, and two must start after the
second reply. Each interval must be shorter than 20 ms. An endpoint
that rounds to the same microsecond as a bounding event is ambiguous.
Reject incomplete samples and retain failure evidence.

Each interval brackets L12A readings with BB3 checks and verifies
the USB link and supply user count twice. Only the two active
samples may include the `op8-nfc-release` consumer. These snapshots
cannot rule out transients. Check the driver's own return status
and retained resources separately. Without `--samples` the checker
validates traffic alone. The earlier `--supply` mode still requires
an asynchronous off write and a longer pulse. Leave the NFC pins and
controller untouched.

The release reader finds the unique USB regulator before the first
interval and checks the same path again at the end. Inside every
interval it reopens the files for the selected regulator and checks
its name, user count and consumer links twice. If a timed measurement
fails, the error reports the phase and completed rows on stderr.
A missed outer deadline also reports the elapsed nanoseconds.
Keep partial rows for diagnosis only. Never splice samples from
different runs or count a partial result as a pass.

#### USB-powered clock measurement

A temporary kernel on project 19821 completed the on and off writes
with replies in 639 and 171 µs. The worker reported success and
released its references. The first independent post-release sample
exceeded the 20 ms window. Subsequent idle checks found BB3 off and
USB still using L12A. That capture qualifies for the traffic check alone.

A fresh boot of the same image with regulator discovery outside
the timed intervals passed the complete check. The two requests
were 108.062 ms apart. The on and off replies took 625 and 18 µs.
All 24 loss counters were zero. The five readings took 3.050 to
18.735 ms each. BB3 enable and settled were both low, high twice,
then low twice. L12A stayed enabled and ready with 1, 2, 2, 1 and
1 users. The Apps RSC, USB and PHY runtime usage counts returned
to their initial values. The worker retained no dependencies.

This verifies one complete clock cycle at the PMIC with an existing
USB supply user. The [separate USB measurement](#usb-as-the-last-linux-user-of-l12a)
observed last-user release with BB3 idle. Clock delivery at H6, an NFC
consumer releasing the final L12A request after a clock cycle and NFC
controller startup remain unverified.

### Separate sleep clock candidate

PM8150 GPIO 3 was an enabled normal digital input in the idle Linux
sample on project 19821. At 0xc200, offsets +4 and +5 both returned
0x10. Bit 7 at +0x46 was set. Direction at +0x40 (bits 1–0) and output
source at +0x44 (bits 3–0) were both zero. This agrees with an older
GPIO listing. See Linux `drivers/pinctrl/qcom/pinctrl-spmi-gpio.c`.

Both project trees contain normal GPIO settings for `mps_otg_en` on
that same pin. Their MP2650 consumer is commented out in the matching
OnePlus source. These unused definitions establish neither a charger
connection nor a clock assignment. Leave GPIO 3 untouched.

## Address reservation with a clock request

The transport package builds a separate, explicitly armed diagnostic,
`oneplus8_nfc_combined.ko`. It reserves 0x28, checks both slider clients
and requires zero adapter retries before requesting active-only BB3
for 500 ms. It drops the clock reference before releasing the address
and rechecks the slider clients. It excludes system sleep, leaves the
bus lock free for slider polling and has no NFC transfer, GPIO, IRQ or
regulator operation. Ownership and retry checks are snapshots. Exclude
other users of the adapter and clock during this check.

Use an isolated ftrace instance with global timestamps. Limit RPMh
`rpmh_send_msg` and `rpmh_tx_done` to the apps RSC and address 0x42904,
and limit sends to active state. Enable only `i2c_read` and `i2c_result`
on adapter 1 for the slider. These events omit transfer payloads.
Allow several nominal 200 ms poll periods on each side of the request.
After stopping the trace, sum every CPU's overrun, commit overrun and
dropped event counters. Prefix the trace with a line of the form
`# drop counters 24 total 0` using the actual counter count and sum.

`python3 -B check_window.py` reads that trace on standard input. It
requires zero losses and a matching completion on each request channel.
A complete slider pair consists of successful three-byte reads at 0x18
then 0x19. Require at least one pair before the request, one while the
vote is active and two after release completes. Pairs crossing a boundary
count only toward timing.

Both trace readers report the shortest and longest pair and the range
of times between poll starts. They reject a pair taking at least 100 ms
or starts at least 400 ms apart. These review limits reflect the 10 Hz
sensors and the 200 ms polling interval. A change needs two fresh samples
in the [slider driver](../oneplus8-alert-slider/driver.c) and its
[state machine](../oneplus8-alert-slider/core.h). The driver times both
reads together, including waits for the bus. A pair taking 100 ms or
more, an error from either sensor or suspension clears the candidate
while retaining the last confirmed profile. After a gap of at least
400 ms, the next timely pair starts a new confirmation. This also applies
to the first profile at probe. The driver uses whole milliseconds, so
it may reject a pair just under a limit. Shorter delays can still span
a switch movement. Verify the slider input separately.

On project 19821 with Linux 7.3.7, the two requests were 508.448 ms
apart. The on and off completions took 617 µs and 142 µs. Both PM8150
flags rose during the reservation and cleared after release. The trace
showed two complete slider pairs before the request, two during it and
three after release, with no dropped events. Poll starts were 207–209 ms
apart. The slider axis, four pin readings, driver bindings and kernel
taint matched their original values after unload. The check sent no
traffic to 0x28. Clock delivery at H6 and the role of G5 remain open.

### Which transfer path does the slider use?

On Linux 7.3.7 the `qcom,geni-i2c` driver at 0x984000 emits one
`geni_i2c_bus_setup` event from its rate callback for every successful
transfer. Its GPI path emits another in `geni_i2c_gpi_xfer`. See
`drivers/i2c/busses/i2c-qcom-geni.c` and `drivers/i2c/i2c-core-base.c`.
An extra event could also mean a retry. The checker accepts only one
setup per successful slider transfer on this specific implementation.

With BB3 idle, a 1.2 second trace on project 19821 captured six complete
pairs of slider reads. All twelve transfers succeeded with one setup
each. Each setup used the 100 kHz entry of the GENI 19.2 MHz table.
This identifies the non-GPI path. The serial engine source is separate
from the NFC reference. Each pair took 1.800–3.583 ms in this sample.

To check an existing trace from the same driver, use a separate instance
with the global trace clock. Filter `i2c_read` to adapter 1 and addresses
0x18 and 0x19, `i2c_result` to adapter 1, and
`qcom_geni_i2c:geni_i2c_bus_setup` to device name `984000.i2c`. Exclude
write and reply events to avoid payloads. Stop before reading. Sum each
CPU's overrun, commit overrun and dropped event counters. Supply a first
line of the form `# drop counters 24 total 0` with the actual count and
sum, then the events starting at the timestamp in seconds with six
decimal places. Run `python3 -B check_adapter.py < trace` here. A partial
pair at either end invalidates this comparison.

On this path the short messages use FIFO. A read of 32 bytes or more
can use serial engine DMA. The simulated adapter tests exercise whole
31, 32 and 255 byte INIT payloads, including failed transfers and late
completion. For both resets the same sizes stop at the header before
a payload read. These tests do not exercise physical DMA. Preserve the
header and payload boundaries. Splitting a payload to avoid DMA would
change the bus transactions.

## Startup transport under test

The archived IN2017 OxygenOS 13.1 kernel and the matching normal-mode
write path in OnePlus `drivers/nfc/nq-nci.c` at `1d2678a3548f` send a
separate **single zero byte** before each command. The kernel attempts
that wake write up to five times on negative errors with a 5–5.1 ms
sleep after each failure. It can proceed to the payload after exhausting
the wake attempts. A successful payload write gets a 1–1.1 ms pause.
Earlier source at `cad09e061ef6` lacks this preface. The archived Android
HAL reads a three-byte NCI header and then the length specified in its
third byte. The stock kernel checks a level-high read interrupt. These
are software call sequences. Electrical timings remain unmeasured.

Do not use a lone zero byte as a presence probe. The reviewed stock path
always attempts a payload, and it supplies no recovery sequence for an
isolated wake. Linux 7.3.7 `drivers/i2c/busses/i2c-qcom-geni.c` excludes
SMBus Quick. It defines an address-only opcode but does not select it
in the transfer path. A zero-length write cannot be assumed to send
only an address.

`exchange.h` implements the reset and initialization exchange with
injected callbacks. It checks the interrupt before **both** writes,
samples it again before each header and payload, and rejects impossible
lengths before the second read. The HAL issues two reads and the
stock kernel checks the line on each read. A continuously asserted level
can cover the response and notification. No second edge is required.
After parsing the last INIT reply, the exchange checks readiness and
requires an idle interrupt within the same deadline. A pending frame
ends the attempt without another read. Any failed wake, short transfer
or readiness loss stops the attempt.
There is no implicit retry, extra command on error, configuration write
or RF discovery.

`i2c-start.c` adapts that exchange to synchronous Linux I²C transfers.
Kbuild compiles it separately as an object without a module entry point.
It is never linked into any diagnostic module. A future owner must pin
the validated client and serialize operations on one session from
acquisition through close. Do not copy or reinitialize it. Exclude other
users, changes to adapter retries, power transitions and suspend throughout.

Both start and finish consume their one opportunity on entry. A refusal
before the first wake leaves `OP8_START_BLOCKED` with zero submissions.
A refusal before the finish wake leaves `OP8_FINISH_BLOCKED` with the
startup transfers still counted. A later low interrupt cannot identify
a previously pending frame. Reentry returns `-EALREADY` without another
sample, allocation or transfer.

The session records an attempted wake or command **before** calling the
bus. Even a failed wake can leave the controller state unknown. Releasing
the transfer buffer cannot authorize a second start. Only confirmed
initialization permits `op8_finish_session`, once, with a fresh readiness
check. The finish uses the same wake and reset exchange and requires a
quiet IRQ after confirmation. Never run it from error cleanup.
`op8_close_session` invalidates the references without traffic and retains
the last state. Call it after synchronous calls return and before releasing
resources, including on cancellation.

The Linux adapter takes the [I²C segment lock](https://www.kernel.org/doc/html/latest/driver-api/i2c.html)
once for a wake and its command. The optional `op8_nci_io` callbacks
`begin_command` and `end_command` must be supplied together. Every
successful acquisition has one release, including on failure. This
prevents a slider poll or a second lock timeout between writes. The
adapter issues two single-message `__i2c_transfer` calls to preserve both
STOPs. Combining both messages would set `STOP_STRETCH` on the first
in the Linux 7.3.7 GENI FIFO path (`drivers/i2c/busses/i2c-qcom-geni.c`).

Each header and payload read takes the lock separately. The adapter
releases the segment before command settling or waiting for a reply.
A busy segment consumes the existing five-second phase budget. After
each contention sleep the adapter checks time, readiness, zero retries
and IRQ. The line must stay low before a write. For a read the adapter
first waits for assertion. If it then observes the line low while trying
to acquire the segment, it stops without waiting for another frame.
A change between samples can still go unnoticed. Before **each** transfer
the adapter repeats those checks under the lock. Owner callbacks
must be local, nonblocking and unable to recurse into this bus. Exclude
concurrent changes to `I2C_RETRIES` through i2c-dev, which can bypass the
segment lock.

`submitted` counts calls into the I²C core. The initial reset uses
positions 1–6 for wake, command, response header and body, then
notification header and body. INIT uses 7–10 and the optional finish
uses 11–16. When `submitted` is nonzero, `last_result` holds the raw
return from the last call. Exactly 1 denotes a completed message.
`status` records the overall outcome, including failures before dispatch
and late or invalid replies. Closing the session or refusing reentry
preserves this evidence.

`reason` records the first cause of failure separately from the error code.
For example, a malformed header and a callback returning `-EPROTO` before
the body can both stop after three submissions with a raw result of 1.
Only the former reports `OP8_HEADER`. At the end of INIT either a pending
frame or lost readiness can return `-EBUSY` after ten submissions.

| Observation | What the caller can conclude |
| --- | --- |
| `OP8_IRQ_PENDING` or `OP8_IRQ_LOST` | The sampled level changed or was unexpected. Leave any pending data unread. |
| `OP8_IRQ_INVALID` or `OP8_NOT_READY` | The IRQ sample or the readiness check failed. No assumption about the other condition is valid. |
| `OP8_TRANSFER` | Inspect the raw result. A failed submission may have reached the chip. |
| `OP8_HEADER` or `OP8_BODY` | Parsing rejected the frame. Never read a body after a rejected header. |
| `OP8_TIME` | A wait, clock or deadline check failed. This does not identify the physical cause. |
| `OP8_SETUP` | Local setup failed. Check the session state and submission count for earlier activity. |

All these failures end the operation. After synchronous return, close the
session locally. Never drain a reply, issue another wake or use the finish
command to recover from an error. Neither releasing the segment nor a
later successful slider poll establishes that the NFC controller is idle.

The lock can still delay the slider during a blocked transfer. Deadlines
reject late results but cannot cancel a kernel call. Runtime power
management can fail before bus activity, and GENI can retain the first
error through later cancellation or abort timeouts. Time expiry, a
readiness change or a failed write can still leave an isolated wake.
The stock driver gives no maximum wake-to-command gap. Never infer a
safe retry or hardware recovery from a software return value.

A board-specific owner remains missing. None of the six distinct stock
trees assigns a direct clock or supply to the NFC node. The kernel's
optional clock and supply lookups depend on properties absent from
these trees. The board drawing identifies BB3 as the intended 19.2 MHz
source. Delivery at the controller is still unmeasured. Do not infer
readiness from a frequency match, a high enable input or an empty
address.

Run the host checks from the repository root with
`nix build --no-link .#checks.x86_64-linux.nfc-preflight`. This includes
the diagnostic modules against kernel doubles, the trace reader, the
packet exchange and the Linux adapter against a simulated bus. Each ARM
development package also runs its diagnostic tests natively.
