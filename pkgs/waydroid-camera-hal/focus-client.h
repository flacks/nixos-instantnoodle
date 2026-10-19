// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Jean Lucas <jean@4ray.co>
#pragma once
#include "control.h"
#include "profile.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <chrono>
#include <map>
#include <mutex>
#include <string>

namespace mobile_camera {
class FocusClient {
    int fd_ = -1;
    Packet wanted_{}, reply_{};
    int last_trigger_ = 0;
    std::string path_;
    void disconnect() { if (fd_ >= 0) ::close(fd_); fd_ = -1; reply_.ack = 0; }
public:
    ~FocusClient() { disconnect(); }
    explicit FocusClient(std::string path = "/dev/mobile-camera/rear.sock") : path_(std::move(path)) {}
    FocusClient(const FocusClient&) = delete;
    FocusClient& operator=(const FocusClient&) = delete;
    uint8_t update(Packet request, bool triggered) {
        const bool changed = !wanted_.sequence || wanted_.mode != request.mode ||
            wanted_.x != request.x || wanted_.y != request.y ||
            wanted_.width != request.width || wanted_.height != request.height ||
            wanted_.active_width != request.active_width || wanted_.active_height != request.active_height ||
            (request.trigger != 0 && request.trigger != last_trigger_);
        last_trigger_ = request.trigger;
        if (changed) {
            request.sequence = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) & INT64_MAX;
            if (request.sequence <= wanted_.sequence) request.sequence = wanted_.sequence + 1;
            wanted_ = request; reply_.ack = 0;
        }
        if (!valid_request(wanted_)) return 0;
        if (fd_ < 0) {
            fd_ = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            sockaddr_un address{}; address.sun_family = AF_UNIX;
            if (path_.size() >= sizeof(address.sun_path)) { disconnect(); return 0; }
            std::memcpy(address.sun_path, path_.c_str(), path_.size() + 1);
            if (fd_ >= 0 && ::connect(fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
                disconnect();
        }
        if (fd_ >= 0) {
            for (int count = 0; count < 8; ++count) {
                Packet response{};
                const auto length = ::recv(fd_, &response, sizeof(response), MSG_DONTWAIT | MSG_TRUNC);
                if (length < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                if (length != sizeof(response)) { disconnect(); break; }
                if (valid_reply(response, wanted_)) reply_ = response;
            }
            if (fd_ >= 0 && ::send(fd_, &wanted_, sizeof(wanted_), MSG_DONTWAIT | MSG_NOSIGNAL) != sizeof(wanted_))
                disconnect();
        }
        return af_state(wanted_.mode, triggered, fd_ >= 0 && acknowledges(reply_, wanted_), reply_.state);
    }
};
// State stays outside the inherited stock HAL classes: their C++ ABI and
// object sizes must remain compatible with the installed 3.5/3.6 libraries.
inline std::mutex clients_lock;
inline std::map<const void*, FocusClient> clients;
inline uint8_t focus_result(const void* session, Packet request, bool triggered) {
    std::lock_guard<std::mutex> lock(clients_lock);
    return clients[session].update(request, triggered);
}
inline void forget_focus(const void* session) {
    std::lock_guard<std::mutex> lock(clients_lock);
    clients.erase(session);
}
}
