#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
umask 077
recipe_dir=$(cd -- "$(dirname -- "$0")" && pwd)
: "${ANDROID_HOME:?Set ANDROID_HOME to an Android SDK with platform 33 and build-tools 34.0.0}"
unset ANDROID_SDK_ROOT
: "${JAVA_HOME:?Set JAVA_HOME to a JDK 17 installation}"
export ANDROID_USER_HOME="${ANDROID_USER_HOME:-${XDG_STATE_HOME:-$HOME/.local/state}/waydroid-camera/aperture-canary}"
mkdir -p "$ANDROID_USER_HOME"
work_dir=$(mktemp -d)
trap 'rm -rf -- "$work_dir"' EXIT
git -C "$work_dir" init -q
git -C "$work_dir" fetch -q --depth=1 https://github.com/LineageOS/android_packages_apps_Aperture.git 8fa490c1cfaf7a5892b903d5238e77f9bebde579
git -C "$work_dir" checkout -q --detach FETCH_HEAD
git -C "$work_dir" apply "$recipe_dir/aperture.patch"
python3 "$recipe_dir/prepare-camera2.py" "$work_dir"
(cd "$work_dir" && ./gradlew --max-workers 6 :app:assembleDebug)
cp "$work_dir/app/build/outputs/apk/debug/app-debug.apk" "${1:-./Aperture-canary.apk}"
sha256sum "${1:-./Aperture-canary.apk}"
