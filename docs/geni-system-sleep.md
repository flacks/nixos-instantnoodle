# GENI UART resources during system sleep

## Evidence and scope

After the LPASS cleanup, the test handset's C54 estimate was 0.527 W during a
ten-minute sleep envelope. The CX/AOSS/DDR collapse counters remained zero.
This is not evidence that one remaining clock alone accounts for that power.

The earlier C52 trace retains the Bluetooth UART clock during system sleep.
A later read-only audit finds the QCA IBS transmit/receive state asleep, no
IBS clock votes, but the GENI controller runtime-active with an open child and
a remaining PM reference. Serial core's OFF transition calls
`pm_runtime_put_sync()`, which cannot suspend a device with remaining usage
or active children. Our kernel's system-sleep callback otherwise only calls
`uart_suspend_port()`.

The audit does **not** justify disabling other resources: camera processing
domains are off, and the camera's critical clock needs separate analysis.
The modem's retained PCIe path is intentional and has working call/SMS wake.
ASPM enablement is policy, not proof of residency. Reading `clk_summary` also
temporarily acquires provider runtime-PM references; its consumer inventory
is not an undisturbed idle snapshot.

## Candidate

`mobile.development.geniSerialSystemSleep` defaults to false and includes
the existing suspend IRQ guard. It backports the approach in upstream
[d0cd9c8d0fd5](https://github.com/torvalds/linux/commit/d0cd9c8d0fd59bc7d140f3d60cf02e1d80376dab)
and the [paired console-resume correction](https://lists.openwall.net/linux-kernel/2026/08/28/1355).

After serial core shuts the port down, force runtime suspend releases its
resources despite retained references. Force resume restores them before
serial startup. Using serial core's `suspended` flag pairs both operations
and also preserves ports intentionally kept awake for a UART wake interrupt.
If force suspend fails, restore the serial port and console ICC tag, since
the PM core does not call system resume for that failed device. Preserve the
existing IRQ mask ownership throughout.

No Bluetooth runtime-idle policy, modem driver, DT, radio preference, firmware,
or automatic-suspend policy changes are included. The empty QCA IBS serial
clock hooks are a separate awake-idle issue.

## Verification and limits

The fixture compiles actual serial-core suspend/resume, GENI suspend/resume,
startup/shutdown/PM, and the runtime-PM force helpers from the target source.
Only external hardware, locking, and ordinary runtime-PM gating are modeled.
The existing image fails the new retained-resource checks. The candidate
passes 22 cases covering pending IRQs, repeated cycles, usage/child blockers,
already-suspended devices, live/suspended consoles, wake-enabled ports and
failed suspend/resume. Six mutations removing the important protections fail.
The patch applies to the reconstructed running source with zero fuzz.

These are source-level results, not Bluetooth hardware qualification or
battery measurements. In particular, a modeled runtime callback failure
does not prove rollback of every possible partial hardware failure.

The next hardware checks, after a verified native build and scoped deployment,
are one short RTC cycle with Bluetooth recovery, then a comparable power
measurement. Keep automatic suspend inhibited. Do not repeat unaffected
touch/PIN checks or remove the established modem wake path to obtain a lower
power number.
