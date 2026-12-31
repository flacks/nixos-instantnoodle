# Waydroid Back after a rotation

On an Android 13 guest, a return from landscape to portrait left the input
viewport and WindowManager at 1080 × 2306 while System UI still evaluated
new touches against 2400 × 962. With 101 px edge widths and a 72 px bottom
gesture area, the right edge began at x = 2299 and the left edge stopped
working at y = 890. A second rotation refreshed both sides.

The navigation bar controller received the portrait configurations. Each
requested bar recreation and none reached the shared Back handler during
the failure. A fresh view can already have its final dimensions at attach
time. In that case it need not receive a configuration change. The existing
[ordinary update path](https://github.com/LineageOS/android_frameworks_base/blob/1e98e743ad0498b80e0f4a2b168ad2ad64858da0/packages/SystemUI/src/com/android/systemui/navigationbar/NavigationBar.java#L853-L873)
also explicitly updates the handler for this reason.

[The patch](refresh-back-bounds.patch) forwards the configuration once
before recreating the bars when the controller's display has a bar. The
shared handler can then set the correct dimensions when its plugin attaches.
The regular update path, gesture regions and user sensitivities are unchanged.

## Replay

Run from this repository's root on x86-64 Linux.

    nix build --no-link -L .#checks.x86_64-linux.waydroid-back-rotation

The JVM check extracts the pinned LineageOS 20 controller callback,
handler configuration, size update and both touch eligibility methods.
It supplies synthetic display dimensions and Android service substitutes.
The fixture models a recreation without a subsequent view callback.
It exercises portrait, landscape, keyboard height changes, bottom and app
exclusions, and a controller without a bar on its own display.

## Guest integration

For a full Android 13 source build, apply the patch under frameworks/base.
For an existing Android 13 development image, the optional
`mobile.androidApps.backRotationFix` uses the same callback in the installed
version of System UI. It requires `displayReconnectFix`. The option defaults
off. The JVM replay alone leaves the guest unchanged.

The [compatibility build](guest/default.nix) targets the 20260927 VANILLA
arm64 system with the 20261022 MAINLINE vendor. It reads the original APK
from the pinned system archive. Its primary DEX already contains every
required reference. The optimizer inlined the helper getter as a field read.
The builder preserves the method IDs, changes one instruction sequence and
checks every other method body. The signer aligns the DEX and resources.
Verification checks the certificate, the full APK hash and every original
payload other than the changed DEX and superseded signature records.

This development image uses Android’s public platform test certificate.
The test signature is reproducible and offers no proof of provenance.
Use the pinned input and output hashes. For production builds apply the
Java patch during the regular platform build and use your own release
signing process. See [Android build signing](https://source.android.com/docs/core/ota/sign_builds).

The launcher checks the image pair, directory inventory, original APK,
precompiled files and replacement APK. It mounts the replacement directory
read-only in the guest so the stock precompiled code cannot be selected.
A System UI mismatch keeps the existing display mounts. Disabling this
option and restarting the container restores the image’s original package
and precompiled files. No Android package installation is needed.

## Device qualification

Verify the APK mapped by the System UI process, the absence of old
precompiled code and the presence of both display mounts.
Keep Android at its normal density. Rotate twice with the keyboard hidden,
then repeat with keyboard open and after closing it. Try each edge at
mid-height and check that map pans and the bottom controls still work.
Compare each new gesture's display size with the current input viewport.
The two gesture histories are separate ring buffers. Old entries can
survive a later successful rotation.
