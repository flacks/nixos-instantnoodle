// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <libyuv/convert.h>
#include <libyuv/planar_functions.h>
#include <cstddef>
#include <cstdint>

namespace mobile_camera {
// The private V4L2 capture supplies a tight Y plane followed by interleaved
// UV. Gralloc may return padded planar, NV12 or NV21 destinations.
inline int copy_nv12(const uint8_t* input, size_t size, int width, int height,
                     void* y_plane, size_t y_stride, void* cb, void* cr,
                     size_t c_stride, size_t step) {
    if (!input || !y_plane || !cb || !cr || width <= 0 || height <= 0 ||
        width > 3840 || height > 2160 || (width & 1) || (height & 1) ||
        y_stride < size_t(width) || y_stride > INT32_MAX || c_stride > INT32_MAX)
        return -1;
    const size_t pixels = size_t(width) * height;
    if (size != pixels + pixels / 2) return -1;
    const auto* uv = input + pixels;
    auto* y = static_cast<uint8_t*>(y_plane);
    auto* u = static_cast<uint8_t*>(cb);
    auto* v = static_cast<uint8_t*>(cr);
    if (step == 1 && c_stride >= size_t(width / 2))
        return libyuv::NV12ToI420(input, width, uv, width, y, y_stride, u, c_stride,
                                  v, c_stride, width, height);
    if (step != 2 || c_stride < size_t(width)) return -1;
    if (v == u + 1) {
        libyuv::CopyPlane(uv, width, u, c_stride, width, height / 2);
    } else if (u == v + 1) {
        // Swapping interleaved chroma is symmetric. This entry point is
        // exported by the Android 13 vendor libyuv.
        return libyuv::NV21ToNV12(input, width, uv, width, y, y_stride, v, c_stride, width, height);
    } else {
        return -1;
    }
    libyuv::CopyPlane(input, width, y, y_stride, width, height);
    return 0;
}
}  // namespace mobile_camera
