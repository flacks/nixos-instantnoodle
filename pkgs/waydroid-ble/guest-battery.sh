#!/usr/bin/env bash
# Development probe for an already running Android 13 container. Run on
# the host. Guest stdin receives only the test code and a battery frame.
set -euo pipefail
test "$#" = 1 && test -s "$1" || { echo 'Expected a locally built classes.dex' >&2; exit 2; }
test "$(stat -c %s "$1")" -le 65536
lxc=(-P /var/lib/waydroid/lxc -n waydroid)
test "$(sudo -n timeout 3 lxc-info "${lxc[@]}" -sH)" = RUNNING
# Android's shell user cannot read the platform's boot class path file.
# Pass only the single path list, never the host environment.
classes=$(sudo -n timeout 3 lxc-attach "${lxc[@]}" --clear-env -- \
    /system/bin/sed -n 's/^export BOOTCLASSPATH //p' /data/system/environ/classpath)
[[ $classes =~ ^[a-zA-Z0-9._/:-]+$ ]]
digest=$(sha256sum <"$1")
digest=${digest%% *}
{
  base64 -w0 <"$1"
  printf '\n'
  head -c 11
} | sudo -n timeout -k 1 12 lxc-attach "${lxc[@]}" --clear-env --uid 2000 --gid 2000 \
    --set-var "BOOTCLASSPATH=$classes" --set-var PATH=/system/bin:/vendor/bin \
    -- /system/bin/sh -c '
      set -eu
      umask 077
      test "$(id -u)" = 2000
      dir=$(mktemp -d /data/local/tmp/ble-battery.XXXXXXXX)
      cleanup() { rm -f "$dir/classes.dex"; rmdir "$dir"; }
      trap cleanup EXIT
      IFS= read -r dex
      printf "%s" "$dex" | base64 -d >"$dir/classes.dex"
      chmod 400 "$dir/classes.dex"
      test "$(sha256sum "$dir/classes.dex" | cut -d" " -f1)" = "$1"
      export ANDROID_ROOT=/system ANDROID_DATA=/data
      export ANDROID_RUNTIME_ROOT=/apex/com.android.runtime ANDROID_ART_ROOT=/apex/com.android.art
      export ANDROID_I18N_ROOT=/apex/com.android.i18n ANDROID_TZDATA_ROOT=/apex/com.android.tzdata
      /apex/com.android.art/bin/dalvikvm64 -cp "$dir/classes.dex" BatteryCheck
    ' battery-check "$digest"
