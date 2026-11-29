#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace venus {

struct Config {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bitrate = 0;
    uint32_t fps = 0;
    uint32_t gopFrames = 30;
    uint32_t profile = 66; // AVC profile_idc: Baseline, Main or High.
    uint32_t level = 0;    // AVC level_idc, or zero to select from the input.
    bool fullRange = false;
    bool constantBitrate = false;
};

uint32_t minimumLevel(const Config& config);

struct Packet {
    std::vector<uint8_t> data; // Annex B parameter sets or one coded picture.
    int64_t ptsUs;
    bool codecConfig;
    bool keyFrame;
};

// Plane pointers are borrowed for the duration of encode(). Strides are bytes.
enum class Layout { I420, NV12, NV21, RGBA, BGRA };
struct Frame {
    Layout layout;
    const uint8_t* plane[3];
    int stride[3];
};

// Single-threaded. encode() releases the input planes before returning and
// appends all currently available packets. finish() appends delayed packets.
class Encoder {
public:
    explicit Encoder(const char* device = "/dev/venus-encoder");
    ~Encoder();
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;

    bool start(const Config& config);
    bool encode(const uint8_t* y, int yStride, const uint8_t* u, int uStride,
                const uint8_t* v, int vStride, int64_t ptsUs, std::vector<Packet>& out);
    bool encode(const Frame& source, int64_t ptsUs, std::vector<Packet>& out);
    bool finish(std::vector<Packet>& out);
    bool setBitrate(uint32_t bitrate);
    bool requestIDR();
    void reset();
    const std::string& error() const { return error_; }

private:
    struct Session;
    std::unique_ptr<Session> session_;
    std::string device_;
    std::string error_;
};

} // namespace venus
