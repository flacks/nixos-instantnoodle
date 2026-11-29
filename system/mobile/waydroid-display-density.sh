#!/system/bin/sh
# Android 13 caches the primary display density when SurfaceFlinger starts.
# Follow the composer's live target. Keep the normal Android default whenever
# it matches so a cold start at a different scale can choose its own density.
target=$(getprop waydroid.host_density)
case "$target" in ''|*[!0-9]*) exit 1 ;; esac
[ "$target" -ge 72 ] || exit 1

attempt=0
while [ "$attempt" -lt 5 ]; do
    info=$(cmd window density) || info=''
    physical=$(printf '%s\n' "$info" | sed -n 's/^Physical density: //p')
    override=$(printf '%s\n' "$info" | sed -n 's/^Override density: //p')
    if [ -n "$physical" ]; then
        if [ "$target" = "$physical" ]; then
            [ -z "$override" ] || cmd window density reset || exit 1
            exit 0
        fi
        [ "$override" = "$target" ] || cmd window density "$target" || exit 1
        exit 0
    fi
    attempt=$((attempt + 1))
    sleep 1
done
exit 1
