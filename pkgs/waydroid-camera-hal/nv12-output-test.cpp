#include "nv12-output.h"
#include "zoom.h"
#include <array>
#include <cassert>
#include <vector>
#include <libyuv/scale.h>

struct Crop { int left, top, width, height; };
struct Output { void* y; size_t yStride; void* cb; void* cr; size_t cStride, chromaStep; };

static void testScaledCrop(const Crop crop, int w, int h) {
    constexpr int sw = 32, sh = 24;
    const int pixels = sw * sh;
    std::vector<uint8_t> input(pixels * 3 / 2), srcU(pixels / 4), srcV(pixels / 4);
    for (int i = 0; i < pixels; ++i) input[i] = i % 3 ? 235 : 16;
    for (int i = 0; i < pixels / 4; ++i) {
        input[pixels + i * 2] = srcU[i] = 16 + (i * 3 % 225);
        input[pixels + i * 2 + 1] = srcV[i] = 240 - (i * 5 % 225);
    }
    // Match the existing HAL's cropped, point-sampled I420 output byte for byte.
    std::vector<uint8_t> ey(w * h), eu(w * h / 4), ev(eu.size());
    const int ci = crop.top / 2 * (sw / 2) + crop.left / 2;
    assert(libyuv::I420Scale(input.data() + crop.top * sw + crop.left, sw,
            srcU.data() + ci, sw / 2, srcV.data() + ci, sw / 2, crop.width, crop.height,
            ey.data(), w, eu.data(), w / 2, ev.data(), w / 2, w, h, libyuv::kFilterNone) == 0);
    for (int layout = 0; layout < 3; ++layout) {
        const int step = layout ? 2 : 1, ys = w + 7, cs = w / 2 * step + 6;
        std::vector<uint8_t> y(ys * h, 255), chroma(cs * h, 255);
        std::vector<uint16_t> scratch(w * h / 4);
        auto* u = chroma.data() + (layout == 2 ? 1 : 0);
        auto* v = layout == 0 ? u + cs * h / 2 : (layout == 2 ? u - 1 : u + 1);
        Output out{y.data(), size_t(ys), u, v, size_t(cs), size_t(step)};
        auto render = [&](const Crop& region, size_t size) {
            return mobile_camera::scale_nv12(input.data(), size, sw, sh, region, w, h,
                    out, scratch.data(), scratch.size() * sizeof(uint16_t));
        };
        assert(render({1, 0, sw - 2, sh}, input.size()) != 0);
        assert(render(crop, input.size() - 1) != 0);
        assert(render(crop, input.size()) == 0);
        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) assert(y[r * ys + c] == ey[r * w + c]);
            for (int c = w; c < ys; ++c) assert(y[r * ys + c] == 255);
        }
        for (int r = 0; r < h / 2; ++r) {
            for (int c = 0; c < w / 2; ++c) {
                assert(u[r * cs + c * step] == eu[r * w / 2 + c]);
                assert(v[r * cs + c * step] == ev[r * w / 2 + c]);
            }
            for (int c = w / 2 * step; c < cs; ++c) {
                assert(chroma[r * cs + c] == 255);
                if (layout == 0) assert(v[r * cs + c] == 255);
            }
        }
    }
}

int main() {
    const int fullW = 3992, fullH = 3000;
    const size_t fullArea = size_t(fullW) * fullH;
    std::vector<uint8_t> pattern(fullArea * 3 / 2, 0x43), planar(pattern.size());
    pattern[fullArea] = 33;
    pattern[fullArea + 1] = 188;
    assert(mobile_camera::copy_nv12(pattern.data(), pattern.size(), fullW, fullH,
            planar.data(), fullW, planar.data() + fullArea, planar.data() + fullArea * 5 / 4, fullW / 2, 1) == 0);
    assert(planar[fullArea] == 33 && planar[fullArea * 5 / 4] == 188 && planar.back() == 0x43);

    testScaledCrop({4, 2, 24, 20}, 12, 10);
    testScaledCrop({4, 0, 24, 24}, 10, 10);
    // A full-resolution zoomed recorder still needs the scaler. Check each
    // padded gralloc layout against the point-sampled I420 used for JPEGs.
    const mobile_camera::Rect active{0, 0, 32, 24};
    const int32_t zoomRequest[] = {12, 8, 8, 6};
    const auto zoom = mobile_camera::center_zoom(active, zoomRequest);
    const auto fullSize = mobile_camera::stream_crop(active, zoom, 32, 24, 32, 24);
    assert(fullSize.width == 8 && fullSize.height == 6);
    testScaledCrop({fullSize.x, fullSize.y, fullSize.width, fullSize.height}, 32, 24);
    constexpr int width = 8, height = 4;
    std::array<uint8_t, 48> source;
    for (unsigned i = 0; i < source.size(); ++i) source[i] = i + 1;
    for (int layout = 0; layout < 3; ++layout) {
        std::array<uint8_t, 48> y{};
        std::array<uint8_t, 32> chroma{};
        const int step = layout == 0 ? 1 : 2;
        const int pitch = layout == 0 ? 6 : 12;
        auto* u = chroma.data() + (layout == 2);
        auto* v = layout == 0 ? chroma.data() + 16 : chroma.data() + (layout == 1);
        auto render = [&](size_t size) {
            return mobile_camera::copy_nv12(source.data(), size, width, height, y.data(), 12,
                                            u, v, pitch, step);
        };
        assert(render(47) != 0 && render(48) == 0);
        for (int r = 0; r < height; ++r) {
            for (int c = 0; c < width; ++c) assert(y[r*12+c] == source[r*width+c]);
            assert(y[r*12+width] == 0);
        }
        for (int r = 0; r < height/2; ++r) {
            for (int c = 0; c < width/2; ++c) {
                assert(u[r*pitch+c*step] == source[32+r*width+c*2]);
                assert(v[r*pitch+c*step] == source[33+r*width+c*2]);
            }
        }
    }
}
