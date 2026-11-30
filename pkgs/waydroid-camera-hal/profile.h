// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Jean Lucas <jean@4ray.co>
#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <linux/videodev2.h>
#include <optional>

namespace mobile_camera {
struct Profile { int video; bool front; bool autofocus; int orientation; float focal_length_mm; float f_number; };
inline std::optional<Profile> profile(int video) {
    // Fixed optics from the Semco IMX586 and Truly IMX471 module configurations.
    if (video == 42) return Profile{42, false, true, 90, 4.745f, 1.75f};
    if (video == 43) return Profile{43, true, false, 90, 3.74f, 2.45f};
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
constexpr unsigned rear_still_width = 3992;
constexpr unsigned rear_still_height = 3000;
inline bool rear_still_size(unsigned width, unsigned height) {
    return width == rear_still_width && height == rear_still_height;
}
constexpr unsigned rear_four_three_height = rear_still_width * 3 / 4;
inline bool rear_still_jpeg(unsigned width, unsigned height) {
    return rear_still_size(width, height) || (width == rear_still_width && height == rear_four_three_height);
}
struct Rect { int32_t x, y, width, height; };
inline std::optional<Rect> focus_region(int32_t width, int32_t height, Rect region, Rect crop,
                                        int32_t stream_width, int32_t stream_height) {
    constexpr int64_t limit = std::numeric_limits<int32_t>::max();
    if (width <= 0 || height <= 0 || stream_width <= 0 || stream_height <= 0 ||
        region.width <= 0 || region.height <= 0 ||
        crop.x < 0 || crop.y < 0 || crop.width <= 0 || crop.height <= 0 ||
        int64_t(crop.x) + crop.width > limit || int64_t(crop.y) + crop.height > limit)
        return std::nullopt;
    // Camera2 metering regions use the active array. Each output stream
    // presents a centered crop of that array at its own aspect ratio.
    const int64_t visible_width = std::min<int64_t>(width, int64_t(height) * stream_width / stream_height);
    const int64_t visible_height = std::min<int64_t>(height, int64_t(width) * stream_height / stream_width);
    const int64_t origin_x = (width - visible_width) / 2;
    const int64_t origin_y = (height - visible_height) / 2;
    int64_t left = std::clamp<int64_t>(region.x - origin_x, 0, visible_width);
    int64_t top = std::clamp<int64_t>(region.y - origin_y, 0, visible_height);
    int64_t right = std::clamp<int64_t>(region.x - origin_x + region.width, 0, visible_width);
    int64_t bottom = std::clamp<int64_t>(region.y - origin_y + region.height, 0, visible_height);
    if (right <= left || bottom <= top) return std::nullopt;
    int64_t x = crop.x + left * crop.width / visible_width;
    int64_t y = crop.y + top * crop.height / visible_height;
    int64_t end_x = crop.x + (right * crop.width + visible_width - 1) / visible_width;
    int64_t end_y = crop.y + (bottom * crop.height + visible_height - 1) / visible_height;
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
