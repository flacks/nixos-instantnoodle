// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Jean Lucas <jean@4ray.co>
#include "control.h"
#include "profile.h"
#include "target.h"
#include <gst/gst.h>
#include <glib-unix.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>

using mobile_camera::Packet;
struct Producer {
    GstElement *pipeline = nullptr, *source = nullptr;
    GMainLoop *loop = nullptr;
    int server = -1, client = -1, lock = -1;
    Packet wanted{}, reply{};
    guint64 selection = 0, stream = 0, submitted = 0;
    bool requested = false, stopping = false, failed = false;
    std::string socket;
    ino_t inode = 0;
    gint64 trace_time = 0;

    static const GstStructure* nested(const GstStructure* s, const char* key) {
        const auto* value = s ? gst_structure_get_value(s, key) : nullptr;
        return value && GST_VALUE_HOLDS_STRUCTURE(value) ? gst_value_get_structure(value) : nullptr;
    }
    void update() {
        if (!requested || stopping) return;
        GstStructure* state = nullptr;
        g_object_get(source, "camera-state", &state, nullptr);
        if (!state) return;
        const auto* result = nested(state, "result");
        const auto* metadata = nested(result, "metadata");
        guint64 next_selection = 0, next_stream = 0, cookie = 0;
        gboolean controllable = FALSE, active = FALSE, valid = FALSE;
        gst_structure_get_uint64(state, "selection-generation", &next_selection);
        gst_structure_get_boolean(state, "can-control", &controllable);
        if (result) {
            gst_structure_get_uint64(result, "stream-generation", &next_stream);
            gst_structure_get_uint64(result, "cookie", &cookie);
            gst_structure_get_boolean(result, "active", &active);
            gst_structure_get_boolean(result, "valid", &valid);
        }
        if (getenv("CAMERA_AF_TRACE") && g_get_monotonic_time() - trace_time > 2000000) {
            trace_time = g_get_monotonic_time();
            g_printerr("Camera AF state: control=%d active=%d valid=%d selection=%" G_GUINT64_FORMAT
                       " stream=%" G_GUINT64_FORMAT " metadata=%d crop=%d\n",
                       controllable, active, valid, next_selection, next_stream,
                       metadata != nullptr, nested(metadata, "ScalerCrop") != nullptr);
        }
        if (selection != next_selection || stream != next_stream || !active || !valid) {
            selection = next_selection; stream = next_stream;
            submitted = reply.ack = 0; reply.state = 0;
        }
        // Only completed requests from this exact camera selection and stream
        // acknowledge a tap. Submission itself is not a focus result.
        if (active && valid && metadata && submitted && cookie == submitted) {
            gint native_state = 0;
            if (gst_structure_get_int(metadata, "AfState", &native_state) &&
                native_state >= 0 && native_state <= 3) {
                reply.ack = submitted; reply.state = native_state;
            }
        }
        if (controllable && metadata && submitted != wanted.sequence) {
            const auto* crop = nested(metadata, "ScalerCrop");
            gint x = 0, y = 0; guint width = 0, height = 0;
            if (!crop || !gst_structure_get_int(crop, "x", &x) ||
                !gst_structure_get_int(crop, "y", &y) ||
                !gst_structure_get_uint(crop, "width", &width) ||
                !gst_structure_get_uint(crop, "height", &height) ||
                width > INT32_MAX || height > INT32_MAX) {
                gst_structure_free(state); return;
            }
            const int mode = mobile_camera::native_mode(wanted.mode, wanted.trigger);
            auto* controls = gst_structure_new("controls", "AfMode", G_TYPE_STRING,
                mode == 0 ? "AfModeManual" : mode == 1 ? "AfModeAuto" : "AfModeContinuous",
                "AfMetering", G_TYPE_STRING, wanted.width && wanted.height ? "AfMeteringWindows" : "AfMeteringAuto", nullptr);
            GValue windows = G_VALUE_INIT;
            g_value_init(&windows, GST_TYPE_ARRAY);
            if (wanted.width && wanted.height) {
                const auto region = mobile_camera::focus_region(wanted.active_width, wanted.active_height,
                    {wanted.x,wanted.y,wanted.width,wanted.height}, {x,y,int32_t(width),int32_t(height)});
                if (!region) { g_value_unset(&windows); gst_structure_free(controls); gst_structure_free(state); return; }
                auto* rectangle = gst_structure_new("rectangle", "x", G_TYPE_INT, region->x,
                    "y", G_TYPE_INT, region->y, "width", G_TYPE_UINT, guint(region->width),
                    "height", G_TYPE_UINT, guint(region->height), nullptr);
                GValue window = G_VALUE_INIT; g_value_init(&window, GST_TYPE_STRUCTURE);
                gst_value_set_structure(&window, rectangle);
                gst_value_array_append_value(&windows, &window);
                g_value_unset(&window); gst_structure_free(rectangle);
            }
            gst_structure_set_value(controls, "AfWindows", &windows); g_value_unset(&windows);
            if (wanted.trigger && mode == 1)
                gst_structure_set(controls, "AfTrigger", G_TYPE_STRING,
                    wanted.trigger == 1 ? "AfTriggerStart" : "AfTriggerCancel", nullptr);
            gboolean accepted = FALSE;
            g_signal_emit_by_name(source, "set-camera-controls", selection, stream,
                                  wanted.sequence, controls, &accepted);
            if (accepted) {
                submitted = wanted.sequence; reply.ack = 0; reply.state = 0;
                // Aggregate status only; never frames or application metadata.
                g_printerr("Camera AF command submitted: mode=%d trigger=%d region=%d\n",
                           wanted.mode, wanted.trigger, wanted.width > 0);
            }
            gst_structure_free(controls);
        }
        gst_structure_free(state);
    }
    static gboolean tick(gpointer data) {
        auto& p = *static_cast<Producer*>(data);
        if (p.server >= 0 && p.client < 0) {
            int fd = accept4(p.server, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (fd >= 0) {
                ucred credential{}; socklen_t length = sizeof(credential);
                if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credential, &length) == 0 &&
                    (credential.uid == 1047 || credential.uid == getuid())) p.client = fd;
                else close(fd);
            }
        }
        if (p.client >= 0) {
            // Bounded work: a misbehaving peer cannot monopolize the GLib loop.
            for (int count = 0; count < 8; ++count) {
                Packet request{};
                const auto length = recv(p.client, &request, sizeof(request), MSG_DONTWAIT | MSG_TRUNC);
                if (length < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                if (length != sizeof(request) || !mobile_camera::valid_request(request)) {
                    close(p.client); p.client = -1; break;
                }
                if (!p.requested || request.sequence != p.wanted.sequence) {
                    p.wanted = request; p.reply = request; p.reply.ack = 0; p.reply.state = 0;
                    p.requested = true;
                }
                p.update();
                if (send(p.client, &p.reply, sizeof(p.reply), MSG_DONTWAIT | MSG_NOSIGNAL) != sizeof(p.reply)) {
                    close(p.client); p.client = -1; break;
                }
            }
        }
        p.update();
        return G_SOURCE_CONTINUE;
    }
    static gboolean bus(GstBus*, GstMessage* message, gpointer data) {
        auto& p = *static_cast<Producer*>(data);
        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
            // Error details can contain stream configuration but no media.
            GError* error = nullptr; gst_message_parse_error(message, &error, nullptr);
            g_printerr("Camera pipeline failed: %s\n", error->message); g_error_free(error);
            p.failed = true; g_main_loop_quit(p.loop);
        } else if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS) g_main_loop_quit(p.loop);
        return G_SOURCE_CONTINUE;
    }
    static gboolean stop(gpointer data) {
        auto& p = *static_cast<Producer*>(data);
        if (!p.stopping) {
            p.stopping = true;
            gst_element_send_event(p.pipeline, gst_event_new_eos());
            g_timeout_add_seconds(2, [](gpointer value) -> gboolean {
                g_main_loop_quit(static_cast<Producer*>(value)->loop); return G_SOURCE_REMOVE;
            }, &p);
        }
        return G_SOURCE_CONTINUE;
    }
    bool listen(const char* path) {
        socket = path;
        lock = open((socket + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) != 0) return false;
        struct stat info{};
        if (lstat(path, &info) == 0) {
            if (!S_ISSOCK(info.st_mode) || info.st_uid != getuid()) return false;
            if (unlink(path) != 0) return false; // Exclusive lock proves prior owner exited.
        } else if (errno != ENOENT) return false;
        server = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        sockaddr_un address{}; address.sun_family = AF_UNIX;
        if (socket.size() >= sizeof(address.sun_path) || server < 0) return false;
        std::memcpy(address.sun_path, path, socket.size() + 1);
        if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
            chmod(path, 0660) != 0 || ::listen(server, 1) != 0 || lstat(path, &info) != 0) return false;
        inode = info.st_ino;
        return true;
    }
    ~Producer() {
        // Reaching NULL releases the real camera before the supervisor can
        // start the other sensor. It never leaves a detached Gst pipeline.
        if (pipeline) { gst_element_set_state(pipeline, GST_STATE_NULL); gst_object_unref(pipeline); }
        if (source) gst_object_unref(source);
        if (client >= 0) close(client);
        if (server >= 0) close(server);
        struct stat info{};
        if (inode && lstat(socket.c_str(), &info) == 0 && info.st_ino == inode) unlink(socket.c_str());
        if (lock >= 0) close(lock);
        if (loop) g_main_loop_unref(loop);
    }
};

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    pw_init(nullptr, nullptr);
    if (argc != 5) { g_printerr("Usage: camera-producer TARGET WIDTH HEIGHT SOCKET-or-dash\n"); return 2; }
    const std::string target = argv[1];
    if (target.empty() || target.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != std::string::npos) {
        g_printerr("Unsupported camera node name\n"); return 2;
    }
    const int width = atoi(argv[2]), height = atoi(argv[3]);
    if (width <= 0 || height <= 0 || width > 8192 || height > 8192) return 2;
    const uint64_t serial = camera_serial(target.c_str());
    if (!serial) { g_printerr("Configured native camera is unavailable or ambiguous\n"); return 1; }
    Producer producer;
    GError* error = nullptr;
    gchar* description = g_strdup_printf("pipewiresrc name=camera target-object=%" G_GUINT64_FORMAT " ! video/x-raw,format=RGBA,width=%d,height=%d,framerate=15/1 ! videorate drop-only=true max-rate=15 ! video/x-raw,framerate=15/1 ! glupload ! glcolorscale ! video/x-raw(memory:GLMemory),format=RGBA,width=1280,height=960,pixel-aspect-ratio=1/1 ! glcolorconvert ! video/x-raw(memory:GLMemory),format=I420,colorimetry=bt709 ! gldownload ! video/x-raw,format=I420 ! jpegenc quality=85 ! fdsink fd=1 sync=false", serial, width, height);
    producer.pipeline = gst_parse_launch(description, &error); g_free(description);
    if (error) { g_printerr("Camera pipeline construction failed: %s\n", error->message); g_error_free(error); return 1; }
    producer.source = gst_bin_get_by_name(GST_BIN(producer.pipeline), "camera");
    producer.loop = g_main_loop_new(nullptr, FALSE);
    if (strcmp(argv[4], "-") && !producer.listen(argv[4])) { g_printerr("Private AF endpoint unavailable\n"); return 1; }
    auto* bus = gst_element_get_bus(producer.pipeline);
    gst_bus_add_watch(bus, Producer::bus, &producer); gst_object_unref(bus);
    g_unix_signal_add(SIGINT, Producer::stop, &producer);
    g_unix_signal_add(SIGTERM, Producer::stop, &producer);
    g_timeout_add(20, Producer::tick, &producer);
    if (gst_element_set_state(producer.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) return 1;
    g_main_loop_run(producer.loop);
    return producer.failed ? 1 : 0;
}
