#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Manual test only. This never contacts a device.
set -euo pipefail
umask 077
if [[ $# != 1 || $1 != *.apk || -e $1 || -L $1 ]]; then
    echo "Usage: bash build.sh /path/to/new-output.apk" >&2
    exit 2
fi
out=$(realpath -m -- "$1")
cd -- "$(dirname -- "$0")"
sdk="${ANDROID_SDK_ROOT:?}"
tool="$sdk/build-tools/35.0.0"
platform="$sdk/platforms/android-36/android.jar"
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

mkdir "$work/test" "$work/classes" "$work/dex"
javac --release 11 -d "$work/test" Session.java Test.java
java -cp "$work/test" org.mobilenixos.instantnoodle.blanktag.Test

javac --release 11 -classpath "$platform" -d "$work/classes" Reader.java Session.java
jar cf "$work/classes.jar" -C "$work/classes" .
"$tool/d8" --lib "$platform" --min-api 28 --output "$work/dex" "$work/classes.jar"
"$tool/aapt2" link -I "$platform" --manifest AndroidManifest.xml -o "$work/base.apk"
zip -q -0 -j "$work/base.apk" "$work/dex/classes.dex"
"$tool/zipalign" 4 "$work/base.apk" "$work/aligned.apk"

# Discard the local signing key with the scratch directory.
STOREPASS=$(head -c24 /dev/urandom | base64)
export STOREPASS
keytool -genkeypair -keystore "$work/test.p12" -storetype PKCS12 -storepass:env STOREPASS \
    -keyalg RSA -keysize 2048 -validity 2 -alias local -dname "CN=Local blank tag reader"
"$tool/apksigner" sign --ks "$work/test.p12" --ks-pass env:STOREPASS --v4-signing-enabled false \
    --out "$work/reader.apk" "$work/aligned.apk"
"$tool/apksigner" verify "$work/reader.apk"
"$tool/zipalign" -c 4 "$work/reader.apk"
permissions=$("$tool/aapt" dump permissions "$work/reader.apk")
test "$permissions" = "package: org.mobilenixos.instantnoodle.blanktag
uses-permission: name='android.permission.NFC'" || { echo "$permissions" >&2; exit 1; }
cp --no-clobber -- "$work/reader.apk" "$out"
cmp "$work/reader.apk" "$out"
sha256sum "$out"
