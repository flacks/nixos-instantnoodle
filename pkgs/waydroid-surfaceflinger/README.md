# SurfaceFlinger refresh during display replacement

A recurring Android 13 compositor crash left a boot animation visible while
media continued playing. The program counter in three reports corresponds to
the timestamp store inside onComposerHalVsync with no display object. The
original trigger for the missing object is still unknown.

In the [LineageOS 20 reference callback](https://github.com/LineageOS/android_frameworks_native/blob/366f0d22a2af53aa7ed02aa8ae77ee59108a51ef/services/surfaceflinger/SurfaceFlinger.cpp#L1878-L1899),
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

This is a candidate for the Android frameworks/native tree. It has no effect
on either phone closure. Verify the actual Android image source and build
the compositor there before a test on the development phone. Check focus
changes between a native app and Waydroid during playback, rotation, screen
off/on, sustained frame delivery and compositor uptime. Check the gesture
hint separately since the System UI overlay loop occurred during recovery.
