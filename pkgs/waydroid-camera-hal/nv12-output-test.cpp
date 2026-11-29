#include "nv12-output.h"
#include <array>
#include <cassert>

int main() {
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
