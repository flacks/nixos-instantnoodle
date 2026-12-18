# QCA6390 failed resume and interface reuse

Run on the build machine with the retained Linux 7.3.7 tree, after applying
the Wi-Fi retention patch. The PCI D0 patch can be present. It affects none
of the callback bodies compiled here.

~~~sh
python3 -B recovery-replay.py "$src/drivers/net/wireless/ath/ath11k" "$src"
~~~

This reproducer checks the failing behavior and two controls. It compiles
the actual WoW resume callback, crash-worker state switch, core halt,
mac80211 reconfiguration failure and removal callbacks and Linux list
insertion validation. The fixture injects an error when removing protocol
offload, models the failure of radio startup and reuses the station's
private storage at reopen. Its controlled schedules model the worker
reaching the lock before, during or after the failed start. The late OFF
warning occurs only when the state changed between the two worker checks.

The failed schedules leave the node attached to the radio when mac80211
clears the in-driver flag. Initializing the node on reuse causes the same
invalid back-link as on the handset. An ordinary crash while ON runs
the halt path. A comparison unwinds membership before reuse and passes.
This comparison models the effect of cleanup only. Calling core_halt on
the live WoW path would also affect peers, work, RCU and management IDs
and needs separate lifecycle and locking review.

A passing replay means the old failure reproduced. For a future repair
require a valid list, one owner of teardown and bounded recovery for each
schedule. The fixture uses a single station, simulated locks, work and
firmware, and a host compiler. It cannot model a real firmware fault,
RTNL progress or wireless connectivity.
