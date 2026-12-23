# SurfaceFlinger refresh during display replacement

A recurring Android 13 compositor crash left a boot animation visible while
media continued playing. The program counter in three reports corresponds to
the timestamp store inside onComposerHalVsync with no display object. The
original trigger for the missing object is still unknown.

In the [LineageOS 20 reference callback](https://github.com/LineageOS/android_frameworks_native/blob/915ad642e331e0f8ea107b5f5519f2c6f1e7e01c/services/surfaceflinger/SurfaceFlinger.cpp#L1878-L1899),
a physical ID can outlive its Android token or DisplayDevice. Both lookups
can return empty under the existing lock. The patch drops a refresh only
when a mapped ID has no live display. A later refresh looks the device up
again. It preserves normal compositor filtering and scheduler sampling.

From the repository root run

    nix build --no-link -L .#checks.x86_64-linux.waydroid-surfaceflinger-vsync

The check compiles the pinned callback twice, removing only tracing and
using stand-ins for the surrounding services. An empty handle fails
deterministically on the old source. The patched callback must skip both
missing-token and missing-device samples, recover on reattachment and
retain existing behavior for active, secondary, rejected and unknown displays.

## Display ID queries during rotation

A separate crash occurred in an Android 13 guest during repeated app switches
and auto-rotation with navigation and music active. The stack showed a null
receiver at `DisplayDevice::getId()` from `SurfaceComposerAIDL::getPhysicalDisplayIds`.
The installed executable calls the getter immediately after looking up the
default display. The [reference implementation](https://github.com/LineageOS/android_frameworks_native/blob/915ad642e331e0f8ea107b5f5519f2c6f1e7e01c/services/surfaceflinger/SurfaceFlinger.cpp#L601-L615)
also dereferences the result without checking it. Both the active display
lookup and the fallback to the primary display can fail during replacement.

The pinned guest's `framework.jar` and `services.jar` show why a blanket
empty result is problematic. `LocalDisplayAdapter` checks the array length,
and `SurfaceControl.getInternalDisplayToken` converts an empty list to null.
ColorFade and display white balance check that token. However,
`DisplayContent.screenshotDisplayLocked` and `UiAutomationConnection.takeScreenshot`
pass it to a capture builder whose build method rejects a null token.

This Waydroid guest uses physical ID 0. During replacement the registration
can remain valid while its device is missing. `skip-missing-display-ids.patch`
retains that ID only for a single registered port 0 with a non-null token.
The patch never caches tokens. A later query rechecks the map. A request to
capture a temporarily missing device can still fail. A genuine disconnect
or ambiguous registration returns an empty list, and callers that require
a token must still handle that condition. Live displays retain their usual
ordering and deduplication.

The command above also exercises the extracted enumeration method. With
only the refresh patch it must still fail on the missing display. With
both patches the tests cover startup, replacement, missing and ambiguous
tokens, ordering and duplicates.

## Combined development trial for the compositor and display policy

The September 27, 2026 Android image lists frameworks/native revision
`e63e83b33ab6cad28d4cca33b67d7c2a71490235`. That revision could not be
retrieved from the public mirror. The reference used above predates the
image and has the same SurfaceFlinger.cpp as the later public revision
`366f0d22a2af53aa7ed02aa8ae77ee59108a51ef`. Use the C++ patches when building
from the matching Android sources.

The opt-in trial guards both paths in the exact arm64 executable from the
pinned OTA and pairs it with the framework change described below. It is specific to the single-display Waydroid configuration.
Nothing imports it into a phone profile.
From this repository with the operator checkout and an ARM builder available,
build the temporary launcher with

```sh
export OPERATOR="$HOME/Sources/nixos"
nix build --no-link --print-out-paths --impure --expr '
  let
    op = builtins.getFlake ("git+file://" + builtins.getEnv "OPERATOR"
      + "?rev=9981144eed9bb752a13885ebc948d5d2198e256e");
    hostPkgs = import op.inputs.nixpkgs { system = "x86_64-linux"; };
    arm = import op.inputs.nixpkgs { system = "aarch64-linux"; };
    waydroid = op.nixosConfigurations.chimera.config.virtualisation.waydroid.package;
  in import ./pkgs/waydroid-surfaceflinger/trial.nix {
    inherit waydroid hostPkgs;
    inherit (arm) python3;
  }'
```

The build checks the system image and both executable hashes. It replaces
56 bytes for refresh and 208 for enumeration in a separate copy.
The build ID is unchanged, so compare the
SHA-256 of the running executable with the hashes in guard-image.py.
QEMU runs the two blocks with synthetic display and token handles. The
refresh test checks the original fault address and timestamp ordering. The
enumeration test detects the unguarded getter and checks both SmallMap
layouts, vector growth, default ordering and reference releases. The launcher checks both originals before
binding two read-only files inside the guest namespace.

Test focus changes between native and Android apps during playback, rotation
and display sleep/wake. Compare process lifetimes and display events.
A stable run alone cannot establish that the missing-display case occurred.
Keep the navigation hint setting fixed during this comparison. Restart with
the installed launcher afterward and verify the original executable,
original services.jar and the absence of both mounts.

## Missing mode settings during a reconnect

During rotation and rapid switching the trial compositor survived but
Android's system_server restarted. A hotplug callback read `defaultMode` from
a null `DesiredDisplayModeSpecs`. The guest's services.jar maps that read to
[LocalDisplayAdapter.java line 384](https://github.com/LineageOS/android_frameworks_base/blob/1e98e743ad0498b80e0f4a2b168ad2ad64858da0/services/core/java/com/android/server/display/LocalDisplayAdapter.java#L381-L401).
The native query can fail when a device disappears after Android has
already obtained its geometry. JNI then returns null. The trace establishes
the null read but does not identify which native error occurred.

`display-modes/missing-mode-specs.patch` routes a missing policy through
the existing invalid-mode check. Android schedules a traversal to reapply
the policy and still publishes any changed dimensions. Apply this patch in
`frameworks/base` when building the corresponding Android framework.
The combined trial exercises the equivalent branch in a copy of services.jar.

    nix build --no-link -L .#checks.x86_64-linux.waydroid-display-modes

This host test extracts the complete update method and its mode helpers
from the pinned LineageOS 20 reference. It supplies synthetic display events
and counts traversal requests. The original method must fail on the named
field. The patched method must handle a first connection, missing settings
with and without a rotation, recovery and a change in refresh rate limits.
The reference is a source match for the failing statement. Qualifying the
framework change on a device still requires a compatible Android build.

### Check the code running in the guest

For the pinned image, `display-modes/build-jar.py` reuses the final
mDisplayModeSpecs reference in v7 to make room for the null check. It keeps
both base mode reads. In updateDisplayModesLocked, PC 0x14d branches to
the normal retry at 0x18b if v15 is null. The existing invalid base mode
at 0x14b still skips the policy check. The DEX line 388 marker moves by
two code units. Method size, other DEX entries and ZIP alignment stay
fixed. The input and output hashes restrict the trial to this exact build.
The build checks the old and new decisions for 18 synthetic inputs.

Check the live system_server file mappings against the mounted framework.
Reject a trial that still executes the original services.odex or loads
its old app image, even if the JAR hash is correct. Check the original
mappings again after restoring the installed launcher. Android may need
extra time on first startup to process the changed framework. Compare
system_server and SurfaceFlinger lifetimes during the stress test. Record
any restart even if the UI recovers on its own.
