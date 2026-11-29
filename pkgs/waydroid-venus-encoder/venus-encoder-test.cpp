#include "venus-encoder.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Deterministic red/cyan chroma patches with nontrivial planar strides. The
// resulting elementary stream can be software decoded to check crop and color.
static bool exercise(venus::Encoder& encoder, const venus::Config& c, int frames, FILE* stream) {
    if (!encoder.start(c)) return false;
    const int ys = c.width + 16, cs = c.width / 2 + 8;
    std::vector<uint8_t> y(ys * c.height, 0xee), u(cs * c.height / 2, 0xee), v = u;
    for (uint32_t row = 0; row < c.height; ++row) {
        std::fill_n(&y[row * ys], c.width / 2, 80);
        std::fill_n(&y[row * ys + c.width / 2], c.width / 2, 160);
    }
    for (uint32_t row = 0; row < c.height / 2; ++row) {
        std::fill_n(&u[row * cs], c.width / 4, 65);
        std::fill_n(&v[row * cs], c.width / 4, 202);
        std::fill_n(&u[row * cs + c.width / 4], c.width / 4, 190);
        std::fill_n(&v[row * cs + c.width / 4], c.width / 4, 40);
    }

    int count = 0, configs = 0, keys = 0;
    bool forcedKey = false;
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i <= frames; ++i) {
        std::vector<venus::Packet> packets;
        // Include negative, duplicate and >32-bit microsecond timestamps.
        auto stamp = [](int n) -> int64_t { return n < 2 ? -17 : 5000000000LL + 33333LL*n; };
        if (i == frames) {
            if (!encoder.finish(packets)) return false;
        } else {
            if (i == 7 && (!encoder.setBitrate(c.bitrate / 2) || !encoder.requestIDR())) return false;
            y[0] = static_cast<uint8_t>(32 + i % 180);
            if (!encoder.encode(y.data(), ys, u.data(), cs, v.data(), cs, stamp(i), packets)) return false;
        }
        for (const auto& packet : packets) {
            if (packet.data.empty() || (stream && fwrite(packet.data.data(), 1, packet.data.size(), stream)
                                                    != packet.data.size())) return false;
            if (packet.codecConfig) {
                if (count || configs || packet.keyFrame) return false;
                ++configs;
            } else {
                if (configs != 1 || packet.ptsUs != stamp(count) || (!count && !packet.keyFrame))
                    return false;
                if (packet.keyFrame) {
                    ++keys;
                    if (count >= 7 && count < 15) forcedKey = true;
                }
                ++count;
            }
        }
    }
    std::vector<venus::Packet> duplicate;
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    fprintf(stderr, "%ux%u @ %u: %d frames %d config %d IDR %.2f fps including drain\n",
            c.width, c.height, c.fps, count, configs, keys, count / elapsed);
    return count == frames && (frames < 15 || forcedKey) && encoder.finish(duplicate) && duplicate.empty();
}

int main(int argc, char** argv) {
    if (argc != 7) {
        fprintf(stderr, "usage: %s DEVICE WIDTH HEIGHT FPS FRAMES NEW_ANNEX_B_FILE\n", argv[0]);
        return 2;
    }
    auto number = [](const char* arg, int max) {
        char* end;
        long value = strtol(arg, &end, 10);
        return *arg && !*end && value > 0 && value <= max ? int(value) : 0;
    };
    venus::Config c;
    c.width = number(argv[2], 4096);
    c.height = number(argv[3], 4096);
    c.fps = number(argv[4], 60);
    int frames = number(argv[5], 1200);
    if (!c.width || c.width % 4 || !c.height || c.height % 2 || !c.fps || !frames) return 2;
    c.profile = 100;
    c.bitrate = c.width > 2000 ? 32000000 : 6000000;
    c.gopFrames = 60;
    venus::Encoder encoder(argv[1]);
    FILE* stream = fopen(argv[6], "wbx");
    if (!stream) { perror("open bitstream"); return 1; }
    // Exercise last-frame drain and repeat recording with the same component.
    bool ok = exercise(encoder, c, 1, nullptr) && exercise(encoder, c, frames, stream);
    if (!ok) fprintf(stderr, "encode/packet validation failed: %s\n", encoder.error().c_str());
    return fclose(stream) == 0 && ok ? 0 : 1;
}
