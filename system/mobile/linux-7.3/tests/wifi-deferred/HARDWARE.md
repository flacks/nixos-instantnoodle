# Why synchronous Wi-Fi recovery timed out

On 18 December 2026 the 7.3.7 synchronous image (SHA-256 prefix
66472298eaf1) repeated the [earlier failure](../wifi-recovery/HARDWARE.md).
The trace had 910 events, no reported loss and three temporary debug
sites. The station was connected before suspend. The disconnected
Wi-Fi Direct interface was paused. The RTC woke the phone after
80.059 s without packet stimuli. The system counted a successful sleep
and separately counted a resume failure on phy0.

The wake command timed out, then the firmware reported RDDM 483.581 ms
later. The following timings use only the boot-time ftrace clock. The
firmware messages and device names come from the separate kernel log.

| Event | Seconds since boot |
|---|---:|
| First ath11k start during PHY resume | 417.600433 |
| QRTR removal during MHI power down | 417.607140 |
| Last MHI client creation pass before timeout | 418.366746 |
| Probe deferred by driver_probe_device | 418.366978 |
| PHY callback returns -ETIMEDOUT | 427.687132 |
| dpm_complete allows probing | 427.707917 |
| QRTR probe starts | 427.711076 |
| QMI new server | 427.715582 |
| Firmware initialization callback | 427.749753 |
| Firmware restart work | 427.750409 |

The QRTR removal, client creation and lone driver_probe_device deferral
before timeout ran on the same MHI worker. The kernel named mhi0_IPCR
for forced deferral, retry and successful probe. The preflight mapped
that device to the Wi-Fi controller. The modem uses mhi1_IPCR.

The resume worker started the radio and waited for the response
that the new endpoint had to carry. Linux could only enable probing
once that callback returned. Increasing the timeout would prolong
the stall. Firmware initialization arrived 62.621 ms after the PHY
returned. Five mac80211 warnings, two more starts and a regulatory
error followed the restart timeout. No reconfiguration completion was
seen in the trace. Carrier was still down at the check 41.3 seconds
after the callback.

The [after-thaw experiment](README.md) moves the restart out of
the callback. This trace tests the old ordering only. Firmware
retention and packet wake remain unproven.
