# Waydroid display integration

The September 2026 Android 13 ARM64 vendor image reconnects display 0 on
`xdg_toplevel.configure`, including focus changes whose dimensions are unchanged.
On Phosh, switching from a native app back to Waydroid can then produce repeated
null client-target buffers while Spotify continues rendering internally. Scrolling
restores presentation; restarting Android is not required.

The patch compares effective dimensions after applying the existing fixed-size
properties. Focus-only configure events preserve the display and input device;
real resize/rotation still updates geometry and calls the existing hotplug path.
Requested dimensions are retained for calibration. No synthetic touch events,
repaint timer, navigation changes, or software rendering are added.

## Display scaling

The composer listens to the mapped window's preferred Wayland scale for the
lifetime of the surface. On compositors that provide only integer output
scales, it accepts changes in either direction. Android renders at the new
pixel size and updates display 0 to Waydroid's standard 180 dpi per 100% of
host scale. For example, 150%, 200%, and 300% select 270, 360, and 540 dpi.
Changing back to the startup density clears the Android display-size override.

Phosh controls display size when its scale changes and when Android starts.
Android's font-size setting remains independently adjustable.

## Build

From this repository's root, build the shared library with the pinned Nixpkgs
on native `aarch64-linux`. On a workstation with native ARM remote builders
configured in `/etc/nix/machines`, run:

```sh
nix build --impure --expr '
  let
    flake = builtins.getFlake (toString ./.);
    pkgs = import flake.inputs.nixpkgs { system = "aarch64-linux"; };
  in pkgs.callPackage ./pkgs/waydroid-hwcomposer {}
' --max-jobs 0 --builders @/etc/nix/machines \
  --no-link --print-out-paths
```

`git-sources.json` pins the Waydroid source, Android interface headers, and
standalone HIDL build recipe. `archives.json` pins the Android headers, static
libraries and official September 27, 2026 system/vendor OTA images. Only generic
shared libraries are extracted from those images for linking; phone partitions,
application data and credentials are not build inputs. The NDK supplies headers
and ARM runtime libraries, **never its x86 compiler binaries**. Native ARM Clang
builds the Android library; the host HIDL generator also builds natively.

The Android library uses Soong’s normal `-DNDEBUG -UDEBUG` release flags
([Android 13 defaults](https://android.googlesource.com/platform/build/soong/+/refs/heads/android13-release/cc/config/global.go)).
Omitting these in the first standalone canary enabled a debug-only assertion on
an empty startup frame, restarting Android’s display service before it recovered.
The callback regression tests keep their explicit checks enabled.

The standalone build recipe and libc++ compatibility definitions are adapted
from Shiro836/waydroid-nvidia's `build/hwcomposer` and `build/hidl-gen`, at the
commit pinned in `git-sources.json`. Its NVIDIA, graphics and policy patches are
not applied. The output contains only the stripped Android display library and
rejects references to Nix build dependencies; build tooling is not installed on
phones.

## Verification and qualification

`test-configure.py` compiles the actual upstream configure callback with minimal
Wayland/property boundary stubs. The old code fails the focus-only test. The
patched code must also preserve real rotation, ignore repeated sizes and invalid
size hints, and honor fixed-size overrides.

The native Nix build passed the callback tests and linked with `--no-undefined`.
All 19 link libraries exported for comparison matched the pinned official images.
The stripped output is about 563 KiB including its store archive and has no Nix
runtime dependencies. The corrected release canary on the test handset passed startup and
six automatic native-app → Waydroid focus cycles (three each for Spotify and
Signal), with stable compositor/framework processes, nondecreasing presented-frame
counters, zero missing-buffer/import errors and no Android crash signals. FD650
GPU acceleration and forced client composition remain enabled. The owner accepted
immediate Spotify and Signal response without a recovery swipe, normal rotation
and scrolling. The shared OnePlus 8 module enables `displayFocusFix` whenever
Waydroid is enabled; the pre-start overlay checks `supported-images.json` and
removes only its own override on incompatible image updates or option disable.

A canary must preserve the original images and Android app data, start in the
existing full-UI mode, confirm accelerated FD650 rendering, and compare repeated
native-app → Waydroid transitions without touch input. Check real rotation and
normal input afterward. Restart the whole Waydroid container to load or remove
an overlay; an in-container framework restart has previously left orphaned
services. Do not switch to per-app windows as part of this fix: their independent
focus-lock deadlock remains bypassed by the existing full-UI launcher patch.

## First frame in the shared window

During a live launch, the Wayland dispatch thread can already be reading the
default queue. Do not wait for a synchronous roundtrip under the compositor's
window lock. The shared XDG window submits an empty initial commit, then the
dispatcher acknowledges the first configure and requests one redraw. The
composing thread defers buffer attachment until that acknowledgement. An early
frame still releases its acquire fence. Startup calibration keeps its synchronous
handshake because it runs before the dispatcher starts.

`test-full-ui.py` checks the actual handshake, callbacks and frame gate with a
delayed configure. On device, check both a cold Waydroid launch from Home and
a direct app shortcut. Rotate both ways, background the window, then check that
the framework and compositor processes survive and still answer display queries.
