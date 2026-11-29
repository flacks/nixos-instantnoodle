#include "venus-encoder.h"

#include <libyuv/convert_from.h>
#include <libyuv/convert_from_argb.h>
#include <libyuv/planar_functions.h>
#include <linux/videodev2.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstring>
#include <map>
#include <utility>

namespace venus {
namespace {

constexpr auto kRaw = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
constexpr auto kEncoded = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
using Clock = std::chrono::steady_clock;

// AVC Annex A, max macroblocks per picture/second and Baseline/Main max kbit/s.
struct Level {
    uint32_t id, frame, rate, kbps;
    int control;
};
constexpr Level levels[] = {
    {10, 99, 1485, 64, V4L2_MPEG_VIDEO_H264_LEVEL_1_0},
    {11, 396, 3000, 192, V4L2_MPEG_VIDEO_H264_LEVEL_1_1},
    {12, 396, 6000, 384, V4L2_MPEG_VIDEO_H264_LEVEL_1_2},
    {13, 396, 11880, 768, V4L2_MPEG_VIDEO_H264_LEVEL_1_3},
    {20, 396, 11880, 2000, V4L2_MPEG_VIDEO_H264_LEVEL_2_0},
    {21, 792, 19800, 4000, V4L2_MPEG_VIDEO_H264_LEVEL_2_1},
    {22, 1620, 20250, 4000, V4L2_MPEG_VIDEO_H264_LEVEL_2_2},
    {30, 1620, 40500, 10000, V4L2_MPEG_VIDEO_H264_LEVEL_3_0},
    {31, 3600, 108000, 14000, V4L2_MPEG_VIDEO_H264_LEVEL_3_1},
    {32, 5120, 216000, 20000, V4L2_MPEG_VIDEO_H264_LEVEL_3_2},
    {40, 8192, 245760, 20000, V4L2_MPEG_VIDEO_H264_LEVEL_4_0},
    {41, 8192, 245760, 50000, V4L2_MPEG_VIDEO_H264_LEVEL_4_1},
    {42, 8704, 522240, 50000, V4L2_MPEG_VIDEO_H264_LEVEL_4_2},
    {50, 22080, 589824, 135000, V4L2_MPEG_VIDEO_H264_LEVEL_5_0},
    {51, 36864, 983040, 240000, V4L2_MPEG_VIDEO_H264_LEVEL_5_1},
    {52, 36864, 2073600, 240000, V4L2_MPEG_VIDEO_H264_LEVEL_5_2},
};

struct Buffer {
    v4l2_buffer info{};
    v4l2_plane plane{};
    Buffer(v4l2_buf_type type, uint32_t index = 0) {
        info.type = type;
        info.memory = V4L2_MEMORY_MMAP;
        info.index = index;
        info.length = 1;
        info.m.planes = &plane;
    }
};

struct Mapping {
    uint8_t* data;
    uint32_t size;
};

int call(int fd, unsigned long request, void* arg) {
    int result;
    do {
        result = ioctl(fd, request, arg);
    } while (result < 0 && errno == EINTR);
    return result;
}

// Find Annex B start codes, including the optional leading zero_byte.
const uint8_t* nextNal(const uint8_t* begin, const uint8_t* end) {
    if (end - begin < 3) return end;
    const uint8_t* pos = begin + 2;
    while (pos < end) {
        pos = static_cast<const uint8_t*>(memchr(pos, 1, end - pos));
        if (!pos) return end;
        if (pos[-1] == 0 && pos[-2] == 0)
            return pos - begin >= 3 && pos[-3] == 0 ? pos - 3 : pos - 2;
        ++pos;
    }
    return end;
}

} // namespace

uint32_t minimumLevel(const Config& c) {
    if (!c.width || !c.height || c.width > 4096 || c.height > 4096 || !c.fps) return 0;
    const uint32_t w = (c.width + 15) / 16, h = (c.height + 15) / 16;
    for (const Level& level : levels) {
        if (w * h <= level.frame && uint64_t(w * h) * c.fps <= level.rate &&
            std::max(w*w, h*h) <= 8 * level.frame &&
            c.bitrate <= level.kbps * (c.profile == 100 ? 1250U : 1000U))
            return level.id;
    }
    return 0;
}

struct Encoder::Session {
    explicit Session(std::string& error) : error(error) {}
    ~Session() {
        if (fd < 0) return;
        for (auto type : {kRaw, kEncoded}) {
            if (type == kRaw ? rawStreaming : captureStreaming)
                call(fd, VIDIOC_STREAMOFF, &type);
        }
        for (auto* queue : {&raw, &capture})
            for (const Mapping& mapping : *queue) munmap(mapping.data, mapping.size);
        close(fd);
    }

    std::string& error;
    int fd = -1;
    Config config;
    std::vector<Mapping> raw, capture;
    std::vector<uint32_t> freeRaw;
    uint32_t stride = 0, rawBytes = 0, captureBytes = 0, uvOffset = 0;
    bool rawStreaming = false, captureStreaming = false, stopped = false, last = false;
    // Encode a positive serial into V4L2's timeval. This preserves arbitrary
    // OMX microsecond timestamps (including negatives and duplicates) on ILP32.
    int64_t serial = 0;
    std::map<int64_t, int64_t> pending;
    std::vector<uint8_t> sps, pps, prefix;
    bool sentConfig = false;

    bool fail(const char* message) {
        error = message;
        return false;
    }
    bool failSys(const char* operation) {
        int saved = errno;
        error = std::string(operation) + ": " + strerror(saved);
        return false;
    }
    bool control(uint32_t id, int value, const char* name) {
        v4l2_control ctrl{};
        ctrl.id = id;
        ctrl.value = value;
        if (call(fd, VIDIOC_S_CTRL, &ctrl) < 0) return failSys(name);
        return true;
    }
    bool bitrate(uint32_t value) {
        if (value < 32000 || value > 160000000) return fail("bitrate outside Venus range");
        // S_CTRL rounds to the closest 100 bit/s supported by the hardware.
        return control(V4L2_CID_MPEG_VIDEO_BITRATE, (value + 50) / 100 * 100, "set bitrate");
    }
    bool configure(const char* device, const Config& c) {
        config = c;
        const uint32_t requiredLevel = minimumLevel(c);
        if (!requiredLevel || (c.width & 1) || (c.height & 1) || !c.gopFrames ||
            c.gopFrames > 65535 || c.fps > 60)
            return fail("unsupported frame dimensions, rate or GOP");
        auto level = std::find_if(std::begin(levels), std::end(levels), [&](const Level& level) {
            return level.id == (c.level ? c.level : requiredLevel);
        });
        if (level == std::end(levels) || level->id < requiredLevel)
            return fail("unsupported AVC level for input");
        config.level = level->id;
        int profile;
        switch (c.profile) {
        case 66: profile = V4L2_MPEG_VIDEO_H264_PROFILE_BASELINE; break;
        case 77: profile = V4L2_MPEG_VIDEO_H264_PROFILE_MAIN; break;
        case 100: profile = V4L2_MPEG_VIDEO_H264_PROFILE_HIGH; break;
        default: return fail("unsupported AVC profile");
        }
        fd = open(device, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return failSys("open Venus encoder");
        v4l2_capability cap{};
        if (call(fd, VIDIOC_QUERYCAP, &cap) < 0) return failSys("VIDIOC_QUERYCAP");
        uint32_t caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
        if (strcmp(reinterpret_cast<char*>(cap.driver), "qcom-venus") ||
            strcmp(reinterpret_cast<char*>(cap.card), "Qualcomm Venus video encoder") ||
            !(caps & V4L2_CAP_VIDEO_M2M_MPLANE) || !(caps & V4L2_CAP_STREAMING))
            return fail("device is not the Qualcomm Venus encoder");
        if (!format(kEncoded, V4L2_PIX_FMT_H264) || !format(kRaw, V4L2_PIX_FMT_NV12)) return false;

        v4l2_selection crop{};
        crop.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        crop.target = V4L2_SEL_TGT_CROP;
        crop.r.width = c.width;
        crop.r.height = c.height;
        if (call(fd, VIDIOC_S_SELECTION, &crop) < 0) return failSys("VIDIOC_S_SELECTION");
        if (crop.r.width != c.width || crop.r.height != c.height || crop.r.top || crop.r.left)
            return fail("Venus adjusted the picture crop");
        v4l2_streamparm rate{};
        rate.type = kRaw;
        rate.parm.output.timeperframe = {1, c.fps};
        if (call(fd, VIDIOC_S_PARM, &rate) < 0) return failSys("VIDIOC_S_PARM");
        if (!control(V4L2_CID_MPEG_VIDEO_H264_PROFILE, profile, "set AVC profile") ||
            !control(V4L2_CID_MPEG_VIDEO_H264_LEVEL, level->control, "set AVC level") ||
            !control(V4L2_CID_MPEG_VIDEO_H264_ENTROPY_MODE,
                     c.profile == 66 ? V4L2_MPEG_VIDEO_H264_ENTROPY_MODE_CAVLC :
                                       V4L2_MPEG_VIDEO_H264_ENTROPY_MODE_CABAC, "set AVC entropy mode") ||
            !control(V4L2_CID_MPEG_VIDEO_BITRATE_MODE,
                     c.constantBitrate ? V4L2_MPEG_VIDEO_BITRATE_MODE_CBR :
                                         V4L2_MPEG_VIDEO_BITRATE_MODE_VBR, "set bitrate mode") ||
            !bitrate(c.bitrate) ||
            !control(V4L2_CID_MPEG_VIDEO_B_FRAMES, 0, "disable B frames") ||
            !control(V4L2_CID_MPEG_VIDEO_GOP_SIZE, c.gopFrames, "set GOP size") ||
            !control(V4L2_CID_MPEG_VIDEO_HEADER_MODE, V4L2_MPEG_VIDEO_HEADER_MODE_JOINED_WITH_1ST_FRAME,
                     "set header mode"))
            return false;
        if (!allocate(kRaw) || !allocate(kEncoded)) return false;
        for (uint32_t i = 0; i < capture.size(); ++i)
            if (!queueCapture(i)) return false;
        auto type = kEncoded;
        if (call(fd, VIDIOC_STREAMON, &type) < 0) return failSys("start capture queue");
        captureStreaming = true;
        return true;
    }
    bool format(v4l2_buf_type type, uint32_t fourcc) {
        v4l2_format fmt{};
        fmt.type = type;
        auto& pix = fmt.fmt.pix_mp;
        pix.pixelformat = fourcc;
        pix.width = config.width;
        pix.height = config.height;
        pix.field = V4L2_FIELD_NONE;
        pix.colorspace = V4L2_COLORSPACE_REC709;
        pix.ycbcr_enc = V4L2_YCBCR_ENC_709;
        pix.xfer_func = V4L2_XFER_FUNC_709;
        pix.quantization = config.fullRange ? V4L2_QUANTIZATION_FULL_RANGE : V4L2_QUANTIZATION_LIM_RANGE;
        if (call(fd, VIDIOC_S_FMT, &fmt) < 0) return failSys("VIDIOC_S_FMT");
        if (pix.pixelformat != fourcc || pix.num_planes != 1 || !pix.plane_fmt[0].sizeimage)
            return fail("unexpected Venus queue format");
        if (type == kEncoded) {
            captureBytes = pix.plane_fmt[0].sizeimage;
        } else {
            rawBytes = pix.plane_fmt[0].sizeimage;
            stride = pix.plane_fmt[0].bytesperline;
            if (pix.height < config.height || pix.height % 32 || stride < config.width ||
                stride % 128 || stride > INT_MAX)
                return fail("invalid Venus NV12 geometry");
            uint64_t offset = uint64_t(stride) * pix.height;
            if (offset + uint64_t(stride) * (config.height / 2) > rawBytes)
                return fail("NV12 planes exceed Venus sizeimage");
            uvOffset = static_cast<uint32_t>(offset);
        }
        return true;
    }
    bool allocate(v4l2_buf_type type) {
        auto& mappings = type == kRaw ? raw : capture;
        v4l2_requestbuffers req{};
        req.type = type;
        req.memory = V4L2_MEMORY_MMAP;
        req.count = 4;
        if (call(fd, VIDIOC_REQBUFS, &req) < 0) return failSys("VIDIOC_REQBUFS");
        if (!req.count || req.count > VIDEO_MAX_FRAME) return fail("invalid Venus buffer count");
        for (uint32_t i = 0; i < req.count; ++i) {
            Buffer buf(type, i);
            if (call(fd, VIDIOC_QUERYBUF, &buf.info) < 0) return failSys("VIDIOC_QUERYBUF");
            if (buf.info.length != 1 || buf.plane.length < (type == kRaw ? rawBytes : captureBytes))
                return fail("short Venus MMAP buffer");
            auto* addr = static_cast<uint8_t*>(mmap(nullptr, buf.plane.length, PROT_READ | PROT_WRITE,
                                                    MAP_SHARED, fd, buf.plane.m.mem_offset));
            if (addr == MAP_FAILED) return failSys("mmap Venus buffer");
            mappings.push_back({addr, buf.plane.length});
            if (type == kRaw) {
                // Padding is never rewritten by I420ToNV12 or by this input queue.
                memset(addr, config.fullRange ? 0 : 16, uvOffset);
                memset(addr + uvOffset, 128, buf.plane.length - uvOffset);
                freeRaw.push_back(i);
            }
        }
        return true;
    }
    bool queueCapture(uint32_t i) {
        Buffer buf(kEncoded, i);
        buf.plane.length = capture[i].size;
        return call(fd, VIDIOC_QBUF, &buf.info) == 0 || failSys("queue bitstream buffer");
    }

    bool unpack(const uint8_t* data, size_t size, int64_t stamp, bool key, std::vector<Packet>& out) {
        const uint8_t* end = data + size;
        const uint8_t* start = nextNal(data, end);
        if (start == end) return fail("missing Annex B start code");
        bool picture = false;
        while (start < end) {
            const uint8_t* payload = start + (start[2] == 1 ? 3 : 4);
            if (payload == end) return fail("empty H.264 NAL unit");
            const uint8_t* next = nextNal(payload + 1, end);
            uint8_t type = *payload & 31;
            if (type == 7 || type == 8) {
                if (!sentConfig) (type == 7 ? sps : pps).assign(start, next);
            } else {
                prefix.insert(prefix.end(), start, next);
                if (type == 5) key = true;
                if (type >= 1 && type <= 5) picture = true;
            }
            start = next;
        }
        if (!picture) return true;
        auto input = pending.find(stamp);
        if (input == pending.end()) return fail("unknown encoded frame timestamp");
        if (!sentConfig) {
            if (sps.empty() || pps.empty()) return fail("missing AVC parameter sets");
            sps.insert(sps.end(), pps.begin(), pps.end());
            out.push_back({std::move(sps), input->second, true, false});
            sentConfig = true;
        }
        out.push_back({std::move(prefix), input->second, false, key});
        prefix.clear();
        pending.erase(input);
        return true;
    }
    bool collect(std::vector<Packet>& out) {
        for (auto type : {kEncoded, kRaw}) {
            auto& mappings = type == kRaw ? raw : capture;
            // The driver can complete an immediately requeued empty buffer after
            // EOS. Stop at LAST and bound work to one pass over each queue.
            for (size_t n = 0; n < mappings.size() && (type == kRaw || !last); ++n) {
                Buffer buf(type);
                if (call(fd, VIDIOC_DQBUF, &buf.info) < 0) {
                    if (errno == EAGAIN) break;
                    return failSys(type == kRaw ? "dequeue input" : "dequeue bitstream");
                }
                auto i = buf.info.index;
                if (i >= mappings.size() || buf.info.length != 1 || (buf.info.flags & V4L2_BUF_FLAG_ERROR))
                    return fail("Venus returned an invalid or damaged buffer");
                if (type == kRaw) {
                    freeRaw.push_back(i);
                    continue;
                }
                uint32_t used = buf.plane.bytesused, offset = buf.plane.data_offset;
                if (used > capture[i].size || offset > used) return fail("invalid bitstream extent");
                int64_t stamp = int64_t(buf.info.timestamp.tv_sec) * 1000000 + buf.info.timestamp.tv_usec;
                if (used > offset && !unpack(capture[i].data + offset, used - offset, stamp,
                                             buf.info.flags & V4L2_BUF_FLAG_KEYFRAME, out))
                    return false;
                last = buf.info.flags & V4L2_BUF_FLAG_LAST;
                if (!last && !queueCapture(i)) return false;
            }
        }
        return true;
    }
    bool wait(Clock::time_point deadline) {
        pollfd pfd{};
        pfd.fd = fd;
        if (!last) pfd.events |= POLLIN;
        if (freeRaw.size() < raw.size()) pfd.events |= POLLOUT;
        do {
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (ms <= 0) return fail("timed out waiting for Venus");
            int result = poll(&pfd, 1, static_cast<int>(ms));
            if (result < 0 && errno == EINTR) continue;
            if (result < 0) return failSys("poll Venus");
            if (result == 0) return fail("timed out waiting for Venus");
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return fail("Venus poll reported a device error");
            return true;
        } while (true);
    }
    bool copyInput(const Frame& frame, Mapping& dest) {
        const int w = config.width, h = config.height;
        const uint8_t* src = frame.plane[0];
        uint8_t* uv = dest.data + uvOffset;
        if (!src || frame.stride[0] < w) return fail("invalid input luma or RGB plane");
        switch (frame.layout) {
            case Layout::I420:
                if (!frame.plane[1] || !frame.plane[2] ||
                    frame.stride[1] < w / 2 || frame.stride[2] < w / 2)
                    return fail("invalid I420 chroma");
                return libyuv::I420ToNV12(src, frame.stride[0], frame.plane[1], frame.stride[1],
                            frame.plane[2], frame.stride[2], dest.data, stride, uv, stride, w, h) == 0;
            case Layout::NV12:
            case Layout::NV21:
                if (!frame.plane[1] || frame.stride[1] < w) return fail("invalid NV12/NV21 chroma");
                if (frame.layout == Layout::NV21) {
                    return libyuv::NV21ToNV12(src, frame.stride[0], frame.plane[1], frame.stride[1],
                                dest.data, stride, uv, stride, w, h) == 0;
                }
                libyuv::CopyPlane(src, frame.stride[0], dest.data, stride, w, h);
                libyuv::CopyPlane(frame.plane[1], frame.stride[1], uv, stride, w, h / 2);
                return true;
            case Layout::RGBA:
            case Layout::BGRA: {
                if (frame.stride[0] < w * 4) return fail("invalid RGB stride");
                // libyuv uses register order: little-endian ABGR is RGBA in memory.
                auto convert = frame.layout == Layout::RGBA ? libyuv::ABGRToNV12 : libyuv::ARGBToNV12;
                return convert(src, frame.stride[0], dest.data, stride, uv, stride, w, h) == 0;
            }
        }
        return fail("unsupported input layout");
    }

    bool encode(const Frame& frame, int64_t pts, std::vector<Packet>& out) {
        if (stopped) return fail("encoder is stopped");
        if (rawStreaming && !collect(out)) return false;
        auto deadline = Clock::now() + std::chrono::seconds(5);
        while (freeRaw.empty()) {
            if (!wait(deadline) || !collect(out)) return false;
        }
        uint32_t i = freeRaw.back();
        auto& dst = raw[i];
        if (!copyInput(frame, dst)) return false;
        Buffer buf(kRaw, i);
        buf.plane.length = dst.size;
        buf.plane.bytesused = rawBytes;
        buf.info.field = V4L2_FIELD_NONE;
        // Rate control on this driver can consult timestamps. Use the nominal
        // frame interval for the token while retaining the caller's exact PTS.
        serial += 1000000 / config.fps;
        buf.info.timestamp.tv_sec = serial / 1000000;
        buf.info.timestamp.tv_usec = serial % 1000000;
        if (call(fd, VIDIOC_QBUF, &buf.info) < 0) return failSys("queue I420 input");
        pending.emplace(serial, pts);
        freeRaw.pop_back();
        if (!rawStreaming) {
            auto type = kRaw;
            if (call(fd, VIDIOC_STREAMON, &type) < 0) return failSys("start raw queue");
            rawStreaming = true;
        }
        return collect(out);
    }
    bool finish(std::vector<Packet>& out) {
        if (stopped) return true;
        if (rawStreaming) {
            v4l2_encoder_cmd cmd{};
            cmd.cmd = V4L2_ENC_CMD_STOP;
            if (call(fd, VIDIOC_ENCODER_CMD, &cmd) < 0) return failSys("drain Venus encoder");
            auto deadline = Clock::now() + std::chrono::seconds(5);
            for (;;) {
                if (!collect(out)) return false;
                if (last && freeRaw.size() == raw.size()) break;
                if (!wait(deadline)) return false;
            }
            if (!pending.empty()) return fail("Venus drained before all pictures were encoded");
        }
        stopped = true;
        return true;
    }
};

Encoder::Encoder(const char* device) : device_(device) {}
Encoder::~Encoder() = default;
void Encoder::reset() { session_.reset(); error_.clear(); }

bool Encoder::start(const Config& c) {
    reset();
    auto session = std::make_unique<Session>(error_);
    if (!session->configure(device_.c_str(), c)) return false;
    session_ = std::move(session);
    return true;
}
bool Encoder::encode(const uint8_t* y, int ys, const uint8_t* u, int us, const uint8_t* v, int vs,
                     int64_t pts, std::vector<Packet>& out) {
    return encode({Layout::I420, {y, u, v}, {ys, us, vs}}, pts, out);
}
bool Encoder::encode(const Frame& frame, int64_t pts, std::vector<Packet>& out) {
    if (!session_) { error_ = "encoder has not started"; return false; }
    return session_->encode(frame, pts, out);
}
bool Encoder::finish(std::vector<Packet>& out) {
    if (!session_) { error_ = "encoder has not started"; return false; }
    return session_->finish(out);
}
bool Encoder::setBitrate(uint32_t bitrate) {
    if (!session_ || session_->stopped) { error_ = "encoder is not active"; return false; }
    Config next = session_->config;
    next.bitrate = bitrate;
    uint32_t level = minimumLevel(next);
    if (!level || level > next.level) return session_->fail("bitrate exceeds active AVC level");
    if (!session_->bitrate(bitrate)) return false;
    session_->config.bitrate = bitrate;
    return true;
}
bool Encoder::requestIDR() {
    if (!session_ || session_->stopped) { error_ = "encoder is not active"; return false; }
    return session_->control(V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME, 0, "request IDR");
}

} // namespace venus
