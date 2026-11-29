// SPDX-License-Identifier: MIT
#pragma once
#include <gst/video/video.h>
#include <libyuv/convert.h>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unistd.h>
#include <vector>

// The private relay treats every write syscall as a complete video frame.
// A short write cannot be completed with another write.
inline bool write_planar_frame(int fd, const GstVideoFrame& frame, int width, int height,
                               std::vector<uint8_t>& packed, GstVideoFormat output = GST_VIDEO_FORMAT_I420) {
    const auto input = GST_VIDEO_FRAME_FORMAT(&frame);
    const bool nv12 = input == GST_VIDEO_FORMAT_NV12;
    if (width <= 0 || height <= 0 || width > 3992 || height > 3000 ||
        (width & 1) || (height & 1) ||
        (!nv12 && input != GST_VIDEO_FORMAT_I420) ||
        (output != input && !(nv12 && output == GST_VIDEO_FORMAT_I420)) ||
        GST_VIDEO_FRAME_WIDTH(&frame) != width || GST_VIDEO_FRAME_HEIGHT(&frame) != height) {
        errno = EINVAL;
        return false;
    }
    const size_t pixels = size_t(width) * height;
    const size_t size = pixels + pixels / 2;
    const unsigned int planes = nv12 ? 2 : 3;
    const uint8_t* src[3]{};
    int stride[3]{};
    bool tight = gst_buffer_n_memory(frame.buffer) == 1 && frame.map[0].size >= size;
    for (unsigned int p = 0; p < planes; ++p) {
        const int bytes = (!p || nv12) ? width : width / 2;
        src[p] = static_cast<const uint8_t*>(GST_VIDEO_FRAME_PLANE_DATA(&frame, p));
        stride[p] = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, p);
        if (!src[p] || (stride[p] > -bytes && stride[p] < bytes)) {
            errno = EINVAL;
            return false;
        }
        const size_t offset = !p ? 0 : p == 1 ? pixels : pixels + pixels / 4;
        tight = tight && stride[p] == bytes && src[p] == frame.map[0].data + offset;
    }
    const uint8_t* data = src[0];
    if (input != output) {
        // An already-running planar relay can consume the ISP output without GL.
        packed.resize(size);
        uint8_t* y = packed.data(), *u = y + pixels, *v = u + pixels / 4;
        if (libyuv::NV12ToI420(src[0], stride[0], src[1], stride[1],
                               y, width, u, width / 2, v, width / 2, width, height)) {
            errno = EINVAL;
            return false;
        }
        data = y;
    } else if (!tight) {
        packed.resize(size);
        auto* dst = packed.data();
        for (unsigned int p = 0; p < planes; ++p) {
            const int bytes = (!p || nv12) ? width : width / 2;
            const int rows = p ? height / 2 : height;
            for (int row = 0; row < rows; ++row) {
                std::memcpy(dst, src[p] + std::ptrdiff_t(row) * stride[p], bytes);
                dst += bytes;
            }
        }
        data = packed.data();
    }
    ssize_t written;
    do {
        written = write(fd, data, size);
    } while (written < 0 && errno == EINTR);
    if (written == ssize_t(size)) return true;
    if (written >= 0) errno = EIO;
    return false;
}
