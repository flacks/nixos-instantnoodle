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
100 kHz when `clock-frequency` is absent. Preserve the shared bus policy.

The check follows enabled pinctrl consumers, GPIO references and hogs, TLMM
reserved ranges, direct interrupts with inherited interrupt parents, and
extended interrupt lists. An unused SPI state and a disabled PCIe controller
can reference candidate pins. GPIO 7 on the audio controller is independent
of TLMM GPIO 7. This check covers standard properties in this board tree.
It cannot resolve arbitrary interrupt maps, private bindings, firmware
ownership, dynamically registered clients or actual electrical state.

## Wiring evidence and limits

OxygenOS 13.1 IN2017 overlays 2 and 16 identify the board option as SN100T
and describe `qcom,nq-nci` at 0x28. Compare the OnePlus SM8250 device tree
source at `01fb3921` under `vendor/qcom/proprietary/devicetree-4.19/19821/`
in `kona-mtp.dtsi` and `kona-pinctrl.dtsi`.

| TLMM GPIO | Signal | Stock behavior |
| ---: | --- | --- |
| 7 | Clock request | Input. The overlay omits a separate clock source vote. |
| 83 | Enable | Active high. Shared power control, so toggling it can affect other functions. |
| 110 | Firmware select | Low for normal operation. |
| 111 | Read interrupt | The overlay has zero flags. The driver explicitly requests level high. |

In OnePlus kernel `1d2678a3548f`, `drivers/nfc/nq-nci.c` requests the
clock input and interrupt in probe. Its `OPLUS_BUG_STABILITY` path asserts
firmware select in `nfcc_hw_check` and assigns `NFCC_SN100_B` in probe
even after a failed check. That assignment cannot verify a physical part.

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

## Offline startup model

Run `python3 -B pkgs/oneplus8-nfc/test_startup.py` from the repository root.
The state machine accepts synthetic NCI 2.x replies only. It produces one
proposed reset requesting that configuration be kept. It proposes INIT
only after a successful response and an explicit confirmation that the
controller kept its configuration. No RF discovery or routing follows.
Close drops model state without proposing another reset. A real transport
would need its own reviewed power and close sequence.

A pending interrupt, a shared owner or firmware mode blocks startup.
The reset response and notification share a five-second deadline.
INIT gets a separate five seconds. Call `expire` on a simulated timer even
if no interrupt arrives. Invalid input ends the attempt. These deadlines
mirror Linux `include/net/nfc/nci_core.h`. Packet layouts follow
`include/net/nfc/nci.h` and `net/nfc/nci/rsp.c`. The example reset fields
follow the [NXP NCI 2.0 example in UM11495](https://www.mouser.com/pdfDocs/UM11495.pdf#page=52).
That manual describes the PN7160. The actual response, shared line
ownership and clock behavior on this board remain unverified.
