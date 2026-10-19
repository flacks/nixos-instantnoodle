// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Jean Lucas <jean@4ray.co>
#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>

namespace mobile_camera {
// Both peers are little-endian ARM. Explicit widths and offsets keep the
// ARM32 Android / AArch64 Linux boundary independent of native long/pointers.
struct Packet {
    uint32_t magic = 0x43414631, version = 1;
    uint64_t sequence = 0;
    int32_t mode = 4, trigger = 0, x = 0, y = 0, width = 0, height = 0;
    int32_t active_width = 1280, active_height = 960;
    uint64_t ack = 0;
    int32_t state = 0;
    uint32_t reserved = 0;
};
static_assert(sizeof(Packet) == 64 && offsetof(Packet, ack) == 48);
// Native triggers apply only to Auto. A continuous-mode START must switch to
// Auto until CANCEL so Android's FOCUSED_LOCKED really holds the selected lens.
inline int native_mode(int mode, int trigger) {
    return mode == 0 ? 0 : mode == 1 || trigger == 1 ? 1 : 2;
}
inline bool valid_request(const Packet& p) {
    return p.magic == 0x43414631 && p.version == 1 && p.sequence > 0 &&
        p.sequence <= uint64_t(std::numeric_limits<int64_t>::max()) &&
        (p.mode == 0 || p.mode == 1 || p.mode == 3 || p.mode == 4) &&
        p.trigger >= 0 && p.trigger <= 2 && p.reserved == 0 &&
        p.active_width > 0 && p.active_height > 0 &&
        p.active_width <= 8192 && p.active_height <= 8192 &&
        p.x >= 0 && p.y >= 0 && p.width >= 0 && p.height >= 0 &&
        int64_t(p.x) + p.width <= p.active_width &&
        int64_t(p.y) + p.height <= p.active_height;
}
inline bool valid_reply(const Packet& reply, const Packet& request) {
    return reply.magic == request.magic && reply.version == request.version &&
        reply.sequence == request.sequence && (reply.ack == 0 || reply.ack == request.sequence) &&
        reply.reserved == 0 && reply.state >= 0 && reply.state <= 3;
}
inline bool acknowledges(const Packet& reply, const Packet& request) {
    return valid_reply(reply, request) && reply.ack == request.sequence;
}
}
