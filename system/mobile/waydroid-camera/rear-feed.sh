#!/usr/bin/env bash
# Diagnostic producer. Its supervising service must bound its lifetime.
set -euo pipefail

: "${CAMERA_PRODUCER:=camera-producer}"
: "${FFMPEG:=ffmpeg}"
: "${CAMERA_TARGET:=libcamera_input._base_soc_0_cci_ac4f000_i2c-bus_0_camera_1a}"
: "${CAMERA_WIDTH:=3992}"
: "${CAMERA_HEIGHT:=3000}"
: "${LOOPBACK_DEVICE:=/dev/video42}"
: "${CAMERA_CONTROL_SOCKET:=/run/waydroid-camera-control/rear.sock}"
export GST_GL_PLATFORM=egl

if (( $# )); then
    if (( $# != 3 )); then exit 2; fi
    if [[ $1 == 1280 && $2 == 960 || $1 == 640 && $2 == 480 ]]; then
        exec "$CAMERA_PRODUCER" "$CAMERA_TARGET" "$CAMERA_WIDTH" "$CAMERA_HEIGHT" "$CAMERA_CONTROL_SOCKET" "$@"
    fi
    exec "$CAMERA_PRODUCER" "$CAMERA_TARGET" "$1" "$2" "$CAMERA_CONTROL_SOCKET" "$@"
fi

# Small libcamera output sizes crop this sensor. Capture the full field before
# GPU resize, preserving a square pixel aspect ratio for Android's rotation.
# The relay already knows the JPEG format and frame rate. FFmpeg otherwise
# samples about 50 frames before forwarding the first one.
"$CAMERA_PRODUCER" "$CAMERA_TARGET" "$CAMERA_WIDTH" "$CAMERA_HEIGHT" "$CAMERA_CONTROL_SOCKET" |
    "$FFMPEG" -hide_banner -loglevel warning -probesize 32 -analyzeduration 1 -fpsprobesize 0 \
        -f mjpeg -framerate 15 -i pipe:0 \
        -c:v copy -f v4l2 "$LOOPBACK_DEVICE"
