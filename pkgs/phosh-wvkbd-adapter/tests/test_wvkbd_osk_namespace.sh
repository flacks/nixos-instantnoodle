#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
  echo "usage: $0 /path/to/wvkbd-mobintl /path/to/strings" >&2
  exit 2
fi

binary="$1"
strings_cmd="$2"
namespace_strings="$($strings_cmd -n 3 "$binary")"

grep -qx 'osk' <<<"$namespace_strings" || {
  echo "wvkbd binary must advertise layer-shell namespace osk" >&2
  exit 1
}

if grep -qx 'wvkbd' <<<"$namespace_strings"; then
  echo "wvkbd binary must not retain the default layer-shell namespace" >&2
  exit 1
fi
