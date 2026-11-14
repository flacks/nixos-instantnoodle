# OnePlus 8 charging policy

Author: Jean Lucas <jean@4ray.co>

This shared opt-in policy requests a retained input-current ceiling from early
boot through stage 2. The charger driver owns source negotiation, temperature checks,
charge thresholds, watchdog protection and sleep recovery. The feature is off
in generic configurations. Automatic normal-policy phone qualification remains
separate from the completed manual higher-current trials.

## Configuration

Use a Mobile NixOS revision containing the OnePlus 8 guarded boot-input request
and higher-current hardware options. Older sources remain usable for generic
configurations. A source with higher-current support but without the boot request
can use `applyDuringBoot = false`; early opt-in is explicitly refused. Locally
prepared source commits are not remotely available until published.

```nix
mobile.oneplus8 = {
  batterySafety = {
    watchdogAFP = true;
    holdBalance = true;
    sleepMonitor = true;
  };
  charging = {
    enable = true;
    mode = "higher"; # Or "standard".
    applyDuringBoot = true; # Default; false applies higher mode only in stage 2.
  };
};
```

Standard requests at most 900 mA input. Higher requests at most 1.8 A input at
fixed 5 V, with the independently guarded 2 A battery-current allowance. Actual
current can be lower because of source capability, temperature, phone load or
threshold holding. An accepted request is reported separately from its effective
readback. This does not enable higher-voltage PD or Warp charging.

In higher mode, early boot selects 1.8 A intent after validating all charging
protections, while input is still inhibited. The existing source and thermal
checks decide when it is safe to use that rate. Standard mode and stage-2-only
configurations retain 900 mA early intent. No additional kernel argument is used.

The ordinary 5% battery boot path remains available. Higher early mode can also
boot below 5% when the exact charger reports healthy active charging, measured
input is 4.5–5.5 V, both programmed and effective AICL limits are at least 1.8 A,
and a present battery is at least 3.6 V, within its 5–45 C alert range and gaining
charge. At least three fresh captures must span ten seconds; unknown readings,
disconnection, voltage sag or stale data reset this interval. A charger's printed
rating or advertised current is insufficient. Unknown percentage alone may use
the complete external-power proof; unknown voltage or power cannot.

Coldplug or a new charger-driver registration starts the stage-2 oneshot. Its
repeated higher request preserves the existing qualification interval. First enabling
the feature on an already-running system takes effect at the next registration
or boot; starting its service manually is an explicit current request. An active
policy's mode change updates its request, and stopping/disabling it requests the
standard ceiling while the exact charger is still present and proven.

## Preserved behavior

The module does not change charge thresholds, desktop power profiles, radios or
suspend settings. The existing lower source budgets, 500 mA holding allowance,
1 A active fallback, real charging-skin sensor, thermal hysteresis, current-drain
interval and safety cutoffs remain in the kernel.

The driver retains the requested ceiling through cable changes and sleep, then
rechecks physical admission. There is no userspace polling timer or resume hook
that treats a lower measured rate as lost intent. Unrelated configuration changes
leave the service unchanged; a later lower request stays respected through those
switches and resumes. Declarative mode applies again to a new driver instance or
boot. A future GNOME control needs its own persisted user-intent interface.

## Identity and failures

Every request verifies the live device, charger/ADC DT properties, protection
parameters and exact loaded charger-module build note against the selected
kernel's packaged note. A changed incompatible running module denies the write.
Matching notes identify the relevant charger binary, not every unrelated kernel
build detail. The module note is not a substitute for packed-image inspection.

The helper writes only `input_current_limit`. It never resumes a latched charging
fault, changes thresholds or manipulates raw PMIC registers. A later verification
failure remains a failure and can make at most one proven standard-ceiling
compensation. A busy kernel is reported as deferred without retry or a claim
that the previous retained intent is known. Device loss or changed identity
prevents a compensation write to another owner.

The oneshot has bounded start/stop operations, no restart loop and a sandbox with
only that input attribute writable. Driver removal stops the device-owned unit;
the next matching registration reapplies the configured mode. See the source
design and implementation plan for the separate Chimera-first rollout checks.
