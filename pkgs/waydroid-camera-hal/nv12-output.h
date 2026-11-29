// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <libyuv/convert.h>
#include <libyuv/planar_functions.h>
#include <libyuv/scale.h>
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

// Preserve the HAL's point sampling and its already computed, even-aligned
// sensor crop. The Android 13 libyuv exports ScalePlane_16 but not NV12Scale:
// a U/V pair is one opaque 16-bit sample when filtering is disabled.
template<class Crop, class Layout>
inline int scale_nv12(const uint8_t* input, size_t size, int sw, int sh, const Crop& crop,
                      int w, int h, const Layout& out, void* scratch, size_t scratch_bytes) {
    if (!input || !out.y || !out.cb || !out.cr || sw <= 0 || sh <= 0 ||
        sw > 3840 || sh > 2160 || w <= 0 || h <= 0 || w > 3840 || h > 2160 ||
        ((sw | sh | w | h | crop.left | crop.top | crop.width | crop.height) & 1) ||
        crop.left < 0 || crop.top < 0 || crop.width <= 0 || crop.height <= 0 ||
        crop.left > sw - crop.width || crop.top > sh - crop.height ||
        size != size_t(sw) * sh * 3 / 2 || size_t(w) > out.yStride ||
        out.yStride > INT32_MAX || out.cStride > INT32_MAX ||
        (reinterpret_cast<uintptr_t>(input) & 1))
        return -1;
    auto* u = static_cast<uint8_t*>(out.cb);
    auto* v = static_cast<uint8_t*>(out.cr);
    const bool planar = out.chromaStep == 1;
    if (planar ? size_t(w / 2) > out.cStride
               : out.chromaStep != 2 || size_t(w) > out.cStride || (v != u + 1 && u != v + 1))
        return -1;

    const bool directUV = !planar && v == u + 1 &&
            !(reinterpret_cast<uintptr_t>(u) & 1) && !(out.cStride & 1);
    if (!directUV && (!scratch || (reinterpret_cast<uintptr_t>(scratch) & 1) ||
                      scratch_bytes < size_t(w) * h / 2))
        return -1;
    const uint8_t* uv = input + size_t(sw) * sh + (crop.top / 2) * sw + crop.left;
    auto* packed = directUV ? u : static_cast<uint8_t*>(scratch);
    const int pitch = directUV ? int(out.cStride) : w;
    libyuv::ScalePlane(input + sw * crop.top + crop.left, sw, crop.width, crop.height,
                       static_cast<uint8_t*>(out.y), out.yStride, w, h, libyuv::kFilterNone);
    libyuv::ScalePlane_16(reinterpret_cast<const uint16_t*>(uv), sw / 2,
                          crop.width / 2, crop.height / 2, reinterpret_cast<uint16_t*>(packed),
                          pitch / 2, w / 2, h / 2, libyuv::kFilterNone);
    if (directUV) return 0;
    if (planar) {
        libyuv::SplitUVPlane(packed, pitch, u, out.cStride, v, out.cStride, w / 2, h / 2);
    } else if (v == u + 1) {
        libyuv::CopyPlane(packed, pitch, u, out.cStride, w, h / 2);
    } else {
        return libyuv::NV21ToNV12(nullptr, 0, packed, pitch, nullptr, 0, v, out.cStride, w, h);
    }
    return 0;
}
}  // namespace mobile_camera
