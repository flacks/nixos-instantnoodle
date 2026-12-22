# Waydroid navigation hint during System UI startup

The navigation bar inflater registers for mode changes in its constructor.
It receives the current user's hint preference later, on attachment. In
gesture mode a newly constructed view can therefore request the hide-hint
overlay while an attached view requests the opposite. Overlay broadcasts
and theme changes both notify the mode listeners again.

The [framework patch](navigation-hint-user-setting.patch) reads the hint
preference for the same Android user whose overlay it updates. Missing or
malformed values use the tuner's default of showing the hint. The local
flag still controls the layout. Simply ignoring repeated mode callbacks
misses a user switch with the same mode and a different preference.

## Reproduce the comparison

Run from the repository root on x86_64 Linux.

```sh
nix build --no-link -L .#checks.x86_64-linux.waydroid-navigation-hint
```

The check applies Waydroid's Android 13 framework patch 0031 to pinned
LineageOS 20 source and checks the resulting file digest. It compiles
the actual mode, tuning and overlay methods, the tuner parser and the
Lineage settings getter with host substitutes for Android services.
Four pairs of mode notifications must cause eight conflicting state
changes before the fix and zero afterward. Further assertions cover
user changes, stale view state, explicit preferences, malformed settings,
button navigation, overlay priority and layout callbacks.

## Scope and device validation

This check builds a JVM test only. To test the source fix on a phone,
apply the patch inside frameworks/base after the Waydroid patches, build
the Android system image and qualify the new image pair. Keep the hint
at its default for the first cold boot. Check that System UI survives
screen-off, Android activities stop relaunching, and both gestures and
button navigation still work. Check explicit hint choices separately.

On an unchanged Android 13 image, hiding the Android gesture hint in
Lineage settings provided a reversible workaround. Two locked starts
with the default hit the ten-second screen-off timeout. Two starts
with the hint hidden finished the broadcast in 37 and 20 ms. This
setting can change Android's bottom inset. The Nix check changes no
phone settings or installed images.
