# D0 station recovery failed the timer control

The experiment in [README.md](README.md) is unsuitable for installation.
On Linux 7.3.7 the timer woke the phone after 79.323 s. The driver sent
the host wake command, timed out waiting for the reply, and received
an MHI firmware crash report. There was no packet stimulus. Firmware
reason 58 from the preceding D0 run was absent from this capture. Its
cause remains unresolved. The Android guest was frozen this time.

The single radio halt ran 573 µs before the start callback. No list
corruption appeared in the capture. Start then waited 10.397 s until
the PHY returned -ETIMEDOUT. There were five mac80211 warnings, two
more starts and no restored carrier in the observation window. No
reconfiguration completion was observed. Firmware restart work began
39.596 ms after the end of dpm_complete, after process thaw.

## Why the callback replay missed this

[replay.c](replay.c) models firmware completion as an independent input.
In the real crash path, ath11k_core_reset calls the non-suspend power
down, which destroys MHI client devices. QCA6390 uses IPCR for QRTR.
A replacement client needs a driver probe to register the endpoint
through which QMI reports firmware readiness. Linux defers new probes
until dpm_complete. That phase follows the return of the PHY resume
callback currently waiting for firmware readiness.

Run the [ordering test](probe-order.py) with a host C compiler and the
patched Linux tree including all board patches, D0 and station recovery.

```sh
python3 -B probe-order.py "$linux"
```

The test compiles the probe gate from really_probe, the block/unblock
helpers, dpm_resume_end and the radio's completion wait. The scheduler,
client replacement and instant firmware response are modeled. The
synchronous wait times out even with a retry and an extended budget.
Keeping an already functional channel or waiting after probing resumes
breaks the dependency in the model. Neither control establishes a safe
driver fix. There was no direct probe trace on this boot.

## Next test

Trace driver_deferred_probe_add, device_unblock_probing, QRTR removal
and probe, QMI firmware initialization and restart. Identify the Wi-Fi
IPCR device separately from the modem using the driver-core deferral
and retry messages. Check for a new client before the timeout and
a successful bind only after probing resumes. If that sequence is absent,
inspect when MHI reaches mission mode. Capture warnings with file paths
as well as the older CPU-prefixed format.

Prototype one deferred restart after thaw with queues still stopped
and a single owner of teardown and station reconfiguration. A successful
WoW return requires working hardware. Calling ieee80211_restart_hw from
inside resume and then returning success risks clearing in_reconfig and
waking queues before its freezable work runs. The early-worker path in
this experiment also needs coverage of that interaction. Simply keeping
the device object across reset would skip the ordinary channel setup
in QRTR early resume, which has already run.

Require clean timer resume, no firmware crash or warnings, uninterrupted
association and usable Wi-Fi before testing packet wake. A successful
reassociation after a crash is a separate recovery result.
