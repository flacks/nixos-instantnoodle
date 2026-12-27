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

Standard requests at most 900 mA input. Higher defaults to 1.8 A input at
fixed 5 V. The qualified 3 A input profile requires an explicit
`maximumInputCurrent = 3000000` and matching kernel support. Both higher
profiles have an independently guarded 2 A battery-current allowance. Actual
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
suspend settings. The existing lower source budgets, 500 mA battery selector during hold,
1 A active fallback, real charging-skin sensor, thermal hysteresis, current-drain
interval and safety cutoffs remain in the kernel.

The driver retains the requested ceiling through cable changes and sleep, then
rechecks physical admission. There is no userspace polling timer or resume hook
that treats a lower measured rate as lost intent. Unrelated configuration changes
leave the service unchanged; a later lower request stays respected through those
switches and resumes. Declarative mode applies again to a new driver instance or
boot. A future GNOME control needs its own persisted user-intent interface.

## USB data power

The configured USB 2.0 gadget requests 500 mA. A port with a higher data
rate still needs a matching cable, negotiated link and power budget. The
[USB-IF guidance](https://compliance.usb.org/index.asp?Format=Standard&UpdateFile=Policies)
distinguishes standard downstream ports from explicitly advertised charging
sources. Check the link speed, gadget allowance and charger limit together.

In Linux 7.3, `drivers/usb/gadget/composite.c` encodes SuperSpeed power in
8 mA units. A 900 mA configuration advertises 896 mA but can pass 900 mA
to the controller. The current SMBX policy rounds 896 mA down to the
500 mA step. Changing just the gadget setting cannot provide a verified
higher rate. Prefer a data port with explicit 5 V Type-C current or USB PD
and confirm the actual contract. An increased budget cannot recover an
input that the charger has shut down for protection.

## Battery draining while plugged in

The charging policy starts `oneplus8-usb-drain.service` in the graphical user
session. It reads the Type-C partner and power role once a minute. A connected
sink can keep its USB data link even after the PMIC suspends power input.
Conversely, the phone can supply power to a keyboard. Neither the data role
nor the PMIC online flag alone establishes that a source is attached.

Above the configured end threshold the SMBX driver deliberately suspends
USB input so the battery can discharge toward the target. This can also
happen after booting Linux at 100% with a saved 75/80 policy. A negotiated
5 V, 3 A source can then show zero measured input. At or below 80% the
driver can reconsider powering the system from USB after its checks.
Starting a fresh charge still requires reaching 75%. See the
[stock and Linux measurements](oneplus8-charge-endpoints.md).

There are two different current limits during a threshold hold. On the
OnePlus 8, even a 5 V, 3 A PD contract leaves USB input capped at 900 mA
while the driver powers the system with main charging off. A weaker
source can reduce this further. The 500 mA battery selector visible at
the same time does not mean current is flowing into the battery.

At the 900 mA input limit the phone can draw at most about 4.5 W from
a nominal 5 V supply. The battery can supply brief peaks or a sustained
shortfall. Check the effective USB limit, measured input and signed net
battery current together. A battery icon or a charger rating alone can
hide that difference.

The monitor checks signed net battery current over six samples spanning
five minutes. It warns once when mean discharge reaches 50 mA and at least
five samples show more than 25 mA of discharge, including the first and last
two readings. A disconnect, a source role or a percentage above a newly
lowered charge target resets the window. Missing readings and long gaps break
the sequence. Three consecutive readings with at most 25 mA discharge clear
the warning. The monitor requests no wake alarms.

If USB still supplies power, the alert suggests reducing load. If input has
stopped, the monitor requests only the latest kernel charger cutoff or
recovery message from this boot. It names a voltage, current or timeout
cutoff only if the driver reported a successful stop. A missing journal,
recovery or unsuccessful stop gives a generic warning. No extra privileges
are required. The monitor cannot reset a fault or change a charge limit.
Keep the existing protection active even if a data connection remains useful.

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
design and implementation plan for the staged hardware qualification.
