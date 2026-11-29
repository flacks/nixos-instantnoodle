// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "profile.h"

namespace mobile_camera {
constexpr int max_digital_zoom = 4;

// The private relay and its active array have even dimensions and zero origin.
inline Rect centered_crop(Rect bounds, int width, int height) {
    width &= ~1;
    height &= ~1;
    return {bounds.x + (((bounds.width - width) / 2) & ~1),
            bounds.y + (((bounds.height - height) / 2) & ~1), width, height};
}

inline Rect center_zoom(Rect active, const int32_t* request) {
    if (!request || request[2] <= 0 || request[3] <= 0) return active;
    auto extent = [](int wanted, int full) {
        const int minimum = ((full / max_digital_zoom) + 1) & ~1;
        return std::clamp(wanted, std::max(2, minimum), full);
    };
    return centered_crop(active, extent(request[2], active.width), extent(request[3], active.height));
}

inline Rect aspect_crop(Rect bounds, int width, int height) {
    return centered_crop(bounds,
            std::min<int64_t>(bounds.width, int64_t(bounds.height) * width / height),
            std::min<int64_t>(bounds.height, int64_t(bounds.width) * height / width));
}

// Map the requested active-array field into the pixels supplied by this
// particular relay mode, using the same viewport as the native focus bridge.
// Then fit the destination aspect ratio without stretching the image.
inline Rect stream_crop(Rect active, Rect zoom, int sw, int sh, int dw, int dh) {
    const Rect source{0, 0, sw, sh};
    const auto visible = focus_region(active.width, active.height, zoom, source, sw, sh);
    if (!visible) return {0, 0, 0, 0};
    const Rect fitted = aspect_crop({0, 0, visible->width, visible->height}, dw, dh);
    return centered_crop(source, fitted.width, fitted.height);
}

inline Rect metering_intersection(Rect crop, const int32_t* region) {
    const int x = std::max(crop.x, region[0]), y = std::max(crop.y, region[1]);
    const int right = std::min(crop.x + crop.width, region[2]);
    const int bottom = std::min(crop.y + crop.height, region[3]);
    if (right <= x || bottom <= y || region[4] <= 0) return {0, 0, 0, 0};
    return {x, y, right - x, bottom - y};
}
}  // namespace mobile_camera
