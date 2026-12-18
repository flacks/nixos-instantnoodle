# Wi-Fi restart after process thaw

18 December 2026 · OnePlus 8 · QCA6390 · Linux 7.3.7

The first [deferred](after-thaw.patch) RAM boot (814c22fdec5b) recovered
without a manual Wi-Fi restart. The [synchronous boot](HARDWARE.md)
timed out waiting for the new QRTR transport. Both lost the station.
Neither qualifies for packet wake.

## Device evidence

One unplugged timer, no packet, call or text stimulus, Android frozen,
unused Wi-Fi Direct paused. The RTC woke the phone after 79.206 s.
Both PCI functions sampled in D0. All 3,218 trace events survived.
The PHY callback took 3.508 s and returned success, compared with
13.609 s and -110 on the previous boot. The firmware wake command
still timed out and MHI reported a firmware crash.

| Event | Seconds after machine suspend ended |
|---|---:|
| Deferred handoff | 3.533555 |
| PHY return | 3.533613 |
| Driver probing enabled | 3.553102 |
| Process thaw started | 3.554996 |
| Restart work | 3.555840 |
| First radio start | 3.563140 |
| QRTR probe | 4.365435 |
| Firmware initialization | 4.415809 |
| Reconfiguration completed | 4.939841 |

One worker started and completed the restart. NetworkManager cycled
the interface afterward and accounted for the two later radio starts.
[The decoder](verdict.py) reports the ordering separately from the
strict single-start, warning-free check. The latter failed. Regulatory
processing returned -22. A local deauthentication 10.005 s after the
first association was followed by reassociation 5.181 s later. The
reason for the local disconnect is unknown. Subsequent HTTPS checks
bound to the Wi-Fi interface returned 200 twice.

## Counter imbalance on teardown

After the driver recovered, mac80211 warned in decrease_tailroom_need_count
and ieee80211_free_keys. The first caller was ieee80211_free_keys_iface,
which flushes pending decrements. Both warnings were on interface close.
A filter for paths beginning with net/ missed the shortened mac80211/key.c
path in one capture. Always capture WARNING lines, including relative paths.

The disconnect path invalidates keys before a restart. Reconfiguration
zeroes the transmit buffer space counters and rebuilds them. In 7.3.7
a tainted key that was never uploaded or already needed space could
receive no reference. Later destruction still subtracts one. This is
sufficient to reproduce both warnings. The actual device key state was
not collected.

[The separate patch](tailroom.patch) counts each linked key when rebuilding.
It clears stale upload state on invalidated keys and skips programming
them. Valid keys still follow the normal offload path. See the [follow-up timer run](TAILROOM.md)
for the hardware result. Use [tailroom.nix](tailroom.nix) for this
variant and [module.nix](module.nix) for the original deferred pair.

From this directory, with a copy of the deferred tree including key.c,
run the following offline checks.

```sh
patch --batch --fuzz=0 -d "$candidate" -p1 <tailroom.patch
python3 -B tailroom.py "$linux" "$candidate"
python3 -B check.py "$candidate" "$linux"
python3 -B mutations.py "$candidate" "$linux"
python3 -B test-verdict.py
python3 -B test-wake.py
python3 -B wake.py "$capture"
```

The fixture compiles the real enable, disable, counter, re-enable and
destroy functions, plus the relevant decrement and warning statements.
It simulates one station, hardware, list iteration, delayed execution
and locking. The two baseline cases give -1 and two warnings. The
offload control gives zero. The 192 candidate cases cover immediate
and deferred destruction, a delayed worker running first, repeated
reconfiguration, valid and invalidated keys and a second valid key.
They do not cover concurrent hardware or all virtual interface types.

## Plan for the follow-up recording

Use the same PCI driver, wake policy and clock. Keep the return criteria
for firmware, PHY, recovery and link continuity separate. Match ce3, ce2
and bhi by the recorded Wi-Fi IRQ mapping on each boot. In three failed
wakes CE3 fired within 100 µs of the WMI wake call. CE2 first fired after
reset. The older D0 boot with a parsed page fault showed CE2 at 22.423 ms.
CE interrupts alone cannot identify a message or prove its delivery.

The first two Wi-Fi BHI interrupts were about 3.349 s apart on all four
boots. In a private trace instance, first verify the mhi0 PCI parent.
Enable only mhi_host/mhi_intvec_states filtered to name == "mhi0".
That event reports the local and device states read by the existing
interrupt handler. Require a state event before attributing either
interrupt to a transition. The four earlier traces lack those fields.
Check both warning sites and the later local disconnect again.
