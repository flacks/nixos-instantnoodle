# Automatic suspend on OnePlus 8

The shared Phosh package protects active PulseAudio playback and microphone
capture from GNOME's automatic suspend. PipeWire's PulseAudio-compatible
streams use this same path. A paused stream releases protection; uncertain
audio-server state keeps it until the current connection has an authoritative
stream snapshot. Calls and the Wi-Fi hotspot retain their own suspend leases.

This package does not enable automatic suspend. GNOME Settings → Power remains
the owner of the automatic-suspend switch and its battery and external-power
delays. Existing per-user choices remain in dconf; the audio guard does not
rewrite them or lock the controls.

## Battery-only defaults

After qualifying sleep/resume on the handset, opt into the existing GNOME policy:

```nix
mobile.phosh.automaticSuspend = {
  enable = true;
  batteryIdleTimeout = 300;
};
mobile.maintenance.inhibitSuspend = false;
```

This supplies unlocked defaults: suspend after five minutes on battery, and stay
awake on external power. GNOME Settings → Power can change the delay or disable
suspend, and those choices survive later configuration switches and reboots.
Existing user settings take priority, including an explicit previous Off choice.
Select the desired policy once in Settings when adopting it; the module does not
reset user settings during activation. Other default delays can be configured
with `batteryIdleTimeout`.

The option defaults to off and refuses a simultaneous remote-maintenance sleep
blocker. A build-server role may hold a separate inhibitor; explicitly disable
that role's inhibitor when choosing phone use. Keep its ordinary service option
available for returning to remote work. The policy uses GNOME's idle handling
and the existing audio/call/hotspot leases; it adds no separate scheduler.

## Development and maintenance roles

`mobile.maintenance.inhibitSuspend = true` deliberately holds a system sleep
blocker for remote work. Clear that option only when the phone is ready to use
its normal GNOME idle policy. A separate build-server inhibitor may also be
present on a handset used for SSH and Nix builds. Disable that role’s inhibitor
before testing persistent automatic suspend.

Changing the Phosh package alone neither releases these development blockers
nor restarts the active desktop during an unrelated configuration switch. The
new package takes effect at the next desktop login or an explicitly requested
desktop restart.

## Qualified behavior and remaining rollout

A bounded handset trial on 2026-11-12 observed playback alone for
76.898 seconds and microphone capture alone for 76.707 seconds. Each interval
included an authenticated 60-second idle notification, 34 stream/policy samples
and no suspend request while the ordinary maintenance blocker was absent.
Silent playback and discarded capture were used; audio was not saved.

After both streams stopped, the existing GNOME power daemon requested one sleep.
The trace recorded a 20.440-second machine-suspend interval, one successful PM
cycle and complete return. All 21 entry, protection, restoration and platform
checks passed. The original desktop and settings were restored. Wake cause was
unattributed; the 20-second RTC alarm does not by itself prove the wake source.
Full modem/data/IMS readiness required 31 postflight polls, so this single check
does not establish immediate or repeated recovery.

Permanent rollout and repeated daily-use cycles remain separate acceptance
steps. Applications using direct ALSA or native PipeWire capture must provide
their own suspend inhibitor; only PulseAudio stream activity is tracked here.
Signal, Element and other application notifications may wait until resume.
Incoming modem call/SMS wake has separate device qualification. These limits
should be accepted before enabling battery automatic suspend on a daily phone.

No new battery measurement was taken in this qualification.

The installed normal profile subsequently passed one five-minute battery-policy
pilot on 2026-11-12. GNOME requested sleep 301.609 seconds after policy enablement;
the trace recorded a 20.102-second machine interval. All 19 entry, owner,
modem-readiness, restoration and cleanup checks passed, with the same Phosh
process and modem generation. Original settings and the development blocker
were restored, and all temporary test files were retired. This qualifies one
normal-profile policy cycle; daily use and repeated cycles remain separate.

## Cellular wake during suspend

To expose **Mobile Settings → Experimental features → Wake for cellular activity**
on a handset with the retained SDX55 link, set
`mobile.oneplus8.modemWake.enable = true;`. Wake stays on unless the operator
selects a different default with `mobile.oneplus8.modemWake.defaultEnabled`
or the user changes the switch. The choice takes effect on the next systemd
suspend. Changing this preference leaves the automatic suspend timer alone.

**Use the off setting only on a test phone.** While it sleeps, calls may be
missed and messages and mobile data may be delayed. The controller requests
wake before the kernel can tell which service has work pending. Calls, SMS,
data and other modem activity therefore share one setting. The switch leaves
cellular service enabled. Other wake sources remain active, and sleep depth
depends on the rest of the hardware.

The suspend service reads the Phosh user's choice before sleep. A failed
query leaves wake alone. A missing or unreadable user database can fall back
to the operator's default. An effective off preference temporarily disables
wake on the MHI controller under the embedded modem's PCI function. Its PCI
parent, the Wi-Fi controller and channel children keep their policies. The
service restores its own change on completion, including a failed attempt.
It checks the controller's identity and reads the switch back both ways.
The kernel recreates the controller's wake source on restore, so its per-source
counters can reset. Use independent timing and memory residency measurements
for power tests.
