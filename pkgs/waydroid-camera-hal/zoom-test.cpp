// SPDX-License-Identifier: Apache-2.0
#include "zoom.h"
#include <cassert>

using mobile_camera::Rect;
static void expect(Rect actual, Rect wanted) {
    assert(actual.x == wanted.x && actual.y == wanted.y &&
           actual.width == wanted.width && actual.height == wanted.height);
}

int main() {
    const Rect active{0, 0, 3840, 2160};
    expect(mobile_camera::center_zoom(active, nullptr), active);
    const int32_t invalid[] = {0, 0, -5, 0};
    expect(mobile_camera::center_zoom(active, invalid), active);
    const int32_t small[] = {999, 123, 1, 1};
    expect(mobile_camera::center_zoom(active, small), {1440, 810, 960, 540});
    const int32_t request[] = {0, 0, 1920, 1080};
    const Rect zoom = mobile_camera::center_zoom(active, request);
    expect(zoom, {960, 540, 1920, 1080});
    // Both 16:9 video outputs, the narrower companion preview, and a full-FOV
    // 4:3 relay use the same active-array crop.
    expect(mobile_camera::stream_crop(active, zoom, 3840, 2160, 3840, 2160), zoom);
    expect(mobile_camera::stream_crop(active, zoom, 3840, 2160, 1920, 1080), zoom);
    expect(mobile_camera::stream_crop(active, zoom, 3840, 2160, 1280, 960),
           {1200, 540, 1440, 1080});
    expect(mobile_camera::stream_crop(active, zoom, 1280, 960, 1280, 960),
           {320, 240, 640, 480});
    const int32_t narrow[] = {0, 0, 1200, 1600};
    const Rect portrait = mobile_camera::center_zoom(active, narrow);
    expect(mobile_camera::stream_crop(active, portrait, 3840, 2160, 1280, 960),
           {1320, 630, 1200, 900});
    const int32_t focus[] = {800, 460, 1120, 720, 850};
    expect(mobile_camera::metering_intersection(zoom, focus), {960, 540, 160, 180});
    const int32_t outside[] = {20, 20, 420, 200, 1000};
    expect(mobile_camera::metering_intersection(zoom, outside), {0, 0, 0, 0});
    // The binned rear active array includes the top and bottom cropped from video.
    const Rect binned{0, 0, 3992, 3000};
    expect(mobile_camera::stream_crop(binned, binned, 3992, 3000, 3992, 2994),
           {0, 2, 3992, 2994});
    const auto four = mobile_camera::center_zoom(binned, small);
    expect(four, {1496, 1124, 998, 750});
    expect(mobile_camera::stream_crop(binned, four, 3992, 3000, 3992, 3000), four);
    expect(mobile_camera::stream_crop(binned, four, 3992, 3000, 1920, 1080),
           {1496, 1220, 998, 560});
    expect(mobile_camera::stream_crop(binned, four, 3840, 2160, 3840, 2160),
           {1440, 810, 960, 540});
    const auto sensor = mobile_camera::focus_region(binned.width, binned.height, four,
            {8, 0, 7984, 6000}, 3992, 3000);
    assert(sensor);
    expect(*sensor, {3000, 2248, 1996, 1500});
    // The zoomed upper-left quadrant of the 4:3 output maps to the same
    // quarter of the physical zoom window through the host AF transport.
    const auto native = mobile_camera::focus_region(3840, 2160, {1200, 540, 720, 540},
                            {0, 0, 8000, 6000}, 1280, 960);
    assert(native);
    expect(*native, {2000, 1500, 2000, 1500});
}
