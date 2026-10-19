#!/system/bin/sh
# SurfaceFlinger's private transaction numbers are version-specific. On
# Android 13, 1008 sets mDebugDisableHWC: GPU client composition remains
# accelerated while bypassing Waydroid's stale HWC presentation path.
# The private transaction is pinned to the installed Android 13 interface.
[ "$(getprop ro.build.version.sdk)" = 33 ] || exit 0

# init's running notification precedes Binder registration on a fresh start.
attempt=0
while [ "$attempt" -lt 20 ]; do
    if [ "$(service check SurfaceFlinger)" = "Service SurfaceFlinger: found" ]; then
        service call SurfaceFlinger 1008 i32 1 >/dev/null
        exit 0
    fi
    attempt=$((attempt + 1))
    sleep 0.25
done
exit 1
