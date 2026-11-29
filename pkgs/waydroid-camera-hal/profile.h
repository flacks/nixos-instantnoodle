// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Jean Lucas <jean@4ray.co>
#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <linux/videodev2.h>
#include <optional>

namespace mobile_camera {
struct Profile { int video; bool front; bool autofocus; int orientation; };
inline std::optional<Profile> profile(int video) {
    if (video == 42) return Profile{42, false, true, 90};
    if (video == 43) return Profile{43, true, false, 90};
    return std::nullopt;
}
// The private front MJPEG relay captures at 1280x960; Camera2 can scale that
// frame to the standard 4:3 SD recorder size without negotiating a new V4L2 mode.
template<class Formats>
inline bool needs_front_sd_output(bool front, const Formats& formats) {
    if (!front) return false;
    bool source = false;
    for (const auto& fmt : formats) {
        if (fmt.fourcc != V4L2_PIX_FMT_MJPEG) continue;
        if (fmt.width == 640 && fmt.height == 480) return false;
        if (fmt.width != 1280 || fmt.height != 960) continue;
        for (const auto& rate : fmt.frameRates) {
            if (rate.durationNumerator != 0 &&
                uint64_t(rate.durationNumerator) * 15 == rate.durationDenominator) source = true;
        }
    }
    return source;
}
struct Rect { int32_t x, y, width, height; };
inline std::optional<Rect> focus_region(int32_t width, int32_t height, Rect region, Rect crop) {
    constexpr int64_t limit = std::numeric_limits<int32_t>::max();
    if (width <= 0 || height <= 0 || region.width <= 0 || region.height <= 0 ||
        crop.x < 0 || crop.y < 0 || crop.width <= 0 || crop.height <= 0 ||
        int64_t(crop.x) + crop.width > limit || int64_t(crop.y) + crop.height > limit)
        return std::nullopt;
    int64_t left = std::clamp<int64_t>(region.x, 0, width);
    int64_t top = std::clamp<int64_t>(region.y, 0, height);
    int64_t right = std::clamp<int64_t>(int64_t(region.x) + region.width, 0, width);
    int64_t bottom = std::clamp<int64_t>(int64_t(region.y) + region.height, 0, height);
    if (right <= left || bottom <= top) return std::nullopt;
    int64_t x = crop.x + left * crop.width / width;
    int64_t y = crop.y + top * crop.height / height;
    int64_t end_x = crop.x + (right * crop.width + width - 1) / width;
    int64_t end_y = crop.y + (bottom * crop.height + height - 1) / height;
    return Rect{int32_t(x), int32_t(y), int32_t(end_x - x), int32_t(end_y - y)};
}
// Android AF state values; native state is libcamera Idle/Scanning/Focused/Failed.
// A result must acknowledge this request's cookie and stream generation.
inline uint8_t af_state(uint8_t mode, bool triggered, bool acknowledged, int native_state) {
    if (mode == 0) return 0;
    if (!acknowledged) return triggered ? 3 : 0;
    if (native_state == 1) return triggered ? 3 : 1;
    if (native_state == 2) return triggered ? 4 : 2;
    if (native_state == 3) return triggered ? 5 : 6;
    return 0;
}
}
