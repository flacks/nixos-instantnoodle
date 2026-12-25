#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm "$work/BatteryCheck.class"; rmdir "$work"' EXIT
javac --release 11 -d "$work" BatteryCheck.java
for level in 0 16 64 99 100; do
  test "$(printf 'BAT1 %s\n' "$level" | java -cp "$work" BatteryCheck)" = "battery=$level"
done
for value in '-' '' '00' '+1' '101' '-1' '17x' '78\nBAT1 32' 'private'; do
  test "$(printf 'BAT1 %b\n' "$value" | java -cp "$work" BatteryCheck)" = unavailable
done
test "$(printf 'BAT1 46' | java -cp "$work" BatteryCheck)" = unavailable
