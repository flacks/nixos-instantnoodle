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

## Device qualification

This check runs on the host. Installing it does not modify the guest.
Apply the patch under frameworks/base when building the matching Waydroid
Android 13 system image. Qualify it with the corresponding vendor image.
Keep Android at its normal density. Rotate twice with the keyboard hidden,
then repeat with keyboard open and after closing it. Try each edge at
mid-height and check that map pans and the bottom controls still work.
Compare each new gesture's display size with the current input viewport.
The two gesture histories are separate ring buffers. Old entries can
survive a later successful rotation.
