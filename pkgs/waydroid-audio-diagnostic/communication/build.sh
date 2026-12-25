#!/usr/bin/env bash
# Build an ephemeral manual-test APK. Supply the SDK jar and put Android
# build tools (including d8), a JDK, and zip on PATH.
set -euo pipefail
test "$#" = 2 || { echo "usage: bash build.sh /path/to/android.jar /path/to/output.apk" >&2; exit 2; }
jar=$(realpath "$1")
out=$(realpath -m "$2")
test ! -e "$out"
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/classes"
javac --release 11 -classpath "$jar" -d "$work/classes" Probe.java
d8 --min-api 31 --lib "$jar" --output "$work" "$work/classes"/org/example/oneplus/communication/*.class
aapt package -f -M AndroidManifest.xml -I "$jar" -F "$work/manifest.apk"
zip -q -j "$work/manifest.apk" "$work/classes.dex"
zipalign 4 "$work/manifest.apk" "$work/aligned.apk"
STOREPASS=$(head -c24 /dev/urandom | base64)
export STOREPASS
keytool -genkeypair -alias local -keystore "$work/key.p12" -storepass:env STOREPASS \
    -keyalg RSA -keysize 2048 -validity 2 -dname "CN=Waydroid call route check"
apksigner sign --ks "$work/key.p12" --ks-pass env:STOREPASS --out "$work/test.apk" "$work/aligned.apk"
apksigner verify "$work/test.apk"
permissions=$(aapt dump permissions "$work/test.apk")
test "$permissions" = "package: org.example.oneplus.communication
uses-permission: name='android.permission.MODIFY_AUDIO_SETTINGS'" || { echo "$permissions"; exit 1; }
cp --no-clobber "$work/test.apk" "$out"
sha256sum "$out"
