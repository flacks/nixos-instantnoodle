# Run from Snapshot's Meson build directory, using its native Cargo toolchain.
set -euo pipefail

export CARGO_HOME="$PWD/cargo-home" CARGO_TARGET_DIR="$PWD/cargo-target"
export XDG_CACHE_HOME="$PWD/test-cache" XDG_CONFIG_HOME="$PWD/test-config"
export GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR="$PWD/data"
export SNAPSHOT_TEST_RESOURCE="$PWD/data/resources/resources.gresource"
export SNAPSHOT_TEST_OUTPUT_DIR="$PWD/test-cache"
export GTK_A11Y=none G_DEBUG=fatal-criticals GSK_RENDERER=cairo GDK_BACKEND=x11
export GST_DEBUG=2 GST_DEBUG_NO_COLOR=1
mkdir -p "$XDG_CACHE_HOME" "$XDG_CONFIG_HOME"
glib-compile-schemas data

: > test-display
Xvfb -displayfd 3 -screen 0 1280x1400x24 -nolisten tcp 3>test-display &
camera_xvfb_pid=$!
trap 'kill "$camera_xvfb_pid"; wait "$camera_xvfb_pid" || true' EXIT
for camera_wait in $(seq 1 50); do
    if test -s test-display; then break; fi
    kill -0 "$camera_xvfb_pid"
    sleep 0.1
done
test -s test-display
export DISPLAY=":$(cat test-display)"
# Match Meson's production features and select both packages together so Cargo
# reuses their GTK/GStreamer dependencies instead of compiling separate graphs.
cargo test --offline --release --manifest-path ../Cargo.toml \
    --workspace --features x11 --lib --bins -- --test-threads=1
