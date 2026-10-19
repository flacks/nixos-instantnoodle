#!/usr/bin/env python3
"""Pinned Android 13 HAL compatibility trial; leave the vendor image intact.

Source equivalent in camera/device/3.4/default/ExternalCameraDevice.cpp:
  const uint8_t facing = ANDROID_LENS_FACING_BACK;  // instead of EXTERNAL

The ARM Thumb instruction at virtual address 0x24b9a initializes the byte
passed to CameraMetadata::update(ANDROID_LENS_FACING = 0x80005). Its ELF
segment has a 0x1000 virtual-to-file offset. Change only that immediate.
This bridge exposes the physical rear sensor, not an external USB camera.
Replace this diagnostic adapter with a source-built HAL before generalizing
to multiple cameras or other Waydroid vendor images.
"""

import hashlib
from pathlib import Path
import sys


STOCK_SHA256 = "9c72c224d1f192466880f7a7c8f3132607e562fe01d38ebc4f3d5ef046ceff0b"
OFFSET = 0x23B9A
CONTEXT = bytes.fromhex("052102200df135028df83500c0f2080120460123")


def patch(data: bytes) -> bytes:
    if hashlib.sha256(data).hexdigest() != STOCK_SHA256:
        raise ValueError("Unsupported camera HAL; refusing to modify it")
    if data[OFFSET - 2 : OFFSET + 18] != CONTEXT:
        raise ValueError("Camera metadata instruction does not match")
    result = bytearray(data)
    result[OFFSET] = 1
    assert sum(a != b for a, b in zip(data, result)) == 1
    return bytes(result)


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(patch(Path(sys.argv[1]).read_bytes()))
