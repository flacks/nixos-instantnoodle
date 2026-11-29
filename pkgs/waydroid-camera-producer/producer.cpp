// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Jean Lucas <jean@4ray.co>
#include "control.h"
#include "profile.h"
#include "target.h"
#include "planar-writer.h"
#include <gst/app/gstappsink.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <gst/gst.h>
#include <glib-unix.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <fcntl.h>
#include <unistd.h>
#include <charconv>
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
    int output_fd = -1, out_width = 1280, out_height = 960;
    GstVideoFormat out_format = GST_VIDEO_FORMAT_I420;
    std::vector<uint8_t> packed;

    bool open_output(bool front, int width, int height, int fps) {
        output_fd = open(front ? "/dev/video43" : "/dev/video42", O_RDWR | O_CLOEXEC);
        if (output_fd < 0) return false;
        v4l2_capability cap{};
        if (ioctl(output_fd, VIDIOC_QUERYCAP, &cap) < 0) return false;
        if (strcmp(reinterpret_cast<char*>(cap.card), front ? "AndroidFrontCamera" : "AndroidRearCamera") ||
            strcmp(reinterpret_cast<char*>(cap.driver), "v4l2 loopback")) {
            errno = ENODEV;
            return false;
        }
        v4l2_format format{};
        format.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        if (ioctl(output_fd, VIDIOC_G_FMT, &format) < 0) return false;
        const auto& pix = format.fmt.pix;
        if (pix.width != uint32_t(width) || pix.height != uint32_t(height) ||
            (pix.pixelformat != V4L2_PIX_FMT_YUV420 && pix.pixelformat != V4L2_PIX_FMT_NV12) ||
            pix.bytesperline != uint32_t(width) ||
            pix.sizeimage != size_t(width) * height * 3 / 2) {
            errno = EINVAL;
            return false;
        }
        // Claim the same mode as the streaming Android capture owner. Keep
        // that lease until the pipeline has joined every streaming callback.
        if (ioctl(output_fd, VIDIOC_S_FMT, &format) < 0) return false;
        v4l2_streamparm parm{};
        parm.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        if (ioctl(output_fd, VIDIOC_G_PARM, &parm) < 0) return false;
        const auto& t = parm.parm.output.timeperframe;
        if (!t.numerator || uint64_t(t.numerator) * fps != t.denominator) {
            errno = EINVAL;
            return false;
        }
        out_format = pix.pixelformat == V4L2_PIX_FMT_NV12 ? GST_VIDEO_FORMAT_NV12 : GST_VIDEO_FORMAT_I420;
        out_width = width;
        out_height = height;
        return true;
    }

    static GstFlowReturn write_sample(GstAppSink* sink, gpointer data) {
        auto& p = *static_cast<Producer*>(data);
        GstSample* sample = gst_app_sink_pull_sample(sink);
        if (!sample) return GST_FLOW_EOS;
        GstVideoInfo info;
        GstVideoFrame frame{};
        bool written = false;
        if (gst_video_info_from_caps(&info, gst_sample_get_caps(sample)) &&
            gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ)) {
            written = write_planar_frame(p.output_fd, frame, p.out_width, p.out_height, p.packed, p.out_format);
            if (!written) g_printerr("Camera relay frame write failed: %s\n", strerror(errno));
            gst_video_frame_unmap(&frame);
        } else {
            g_printerr("Could not map the negotiated camera relay frame\n");
        }
        gst_sample_unref(sample);
        return written ? GST_FLOW_OK : GST_FLOW_ERROR;
    }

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
            const auto region = mobile_camera::focus_region(wanted.active_width, wanted.active_height,
                {wanted.x, wanted.y, wanted.width, wanted.height}, {x, y, int32_t(width), int32_t(height)},
                out_width, out_height);
            const int mode = mobile_camera::native_mode(wanted.mode, wanted.trigger);
            auto* controls = gst_structure_new("controls", "AfMode", G_TYPE_STRING,
                mode == 0 ? "AfModeManual" : mode == 1 ? "AfModeAuto" : "AfModeContinuous",
                "AfMetering", G_TYPE_STRING, region ? "AfMeteringWindows" : "AfMeteringAuto", nullptr);
            GValue windows = G_VALUE_INIT;
            g_value_init(&windows, GST_TYPE_ARRAY);
            if (region) {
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
                           wanted.mode, wanted.trigger, region.has_value());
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
            GError* error = nullptr;
            gchar* detail = nullptr;
            gst_message_parse_error(message, &error, &detail);
            g_printerr("Camera pipeline failed at %s: %s%s%s\n",
                       GST_OBJECT_NAME(GST_MESSAGE_SRC(message)), error->message,
                       detail ? " — " : "", detail ? detail : "");
            g_free(detail);
            g_error_free(error);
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
        if (output_fd >= 0) close(output_fd);
        if (client >= 0) close(client);
        if (server >= 0) close(server);
        struct stat info{};
        if (inode && lstat(socket.c_str(), &info) == 0 && info.st_ino == inode) unlink(socket.c_str());
        if (lock >= 0) close(lock);
        if (loop) g_main_loop_unref(loop);
    }
};

// The source pad template includes unsupported formats. Inspect the selected
// device's EnumFormat capabilities before requesting the direct ISP route.
static bool advertises_nv12(uint64_t serial, GstCaps* wanted) {
    GstDeviceProvider* provider = gst_device_provider_factory_get_by_name("pipewiredeviceprovider");
    if (!provider) return false;
    GList* devices = gst_device_provider_get_devices(provider);
    bool supported = false;
    for (GList* it = devices; it && !supported; it = it->next) {
        auto* device = GST_DEVICE(it->data);
        guint64 device_serial = 0;
        g_object_get(device, "serial", &device_serial, nullptr);
        if (device_serial == serial) {
            GstCaps* caps = gst_device_get_caps(device);
            for (guint i = 0; caps && i < gst_caps_get_size(caps); ++i) {
                const GstStructure* format = gst_caps_get_structure(caps, i);
                if (!gst_structure_has_field(format, "format") ||
                    !gst_structure_has_field(format, "colorimetry")) continue;
                GstCaps* one = gst_caps_copy_nth(caps, i);
                supported = gst_caps_can_intersect(one, wanted);
                gst_caps_unref(one);
                if (supported) break;
            }
            if (caps) gst_caps_unref(caps);
        }
    }
    g_list_free_full(devices, gst_object_unref);
    gst_object_unref(provider);
    return supported;
}

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    pw_init(nullptr, nullptr);
    if (argc != 5 && argc != 8) {
        g_printerr("Usage: camera-producer TARGET WIDTH HEIGHT SOCKET-or-dash [RELAY_WIDTH RELAY_HEIGHT FPS]\n");
        return 2;
    }
    const std::string target = argv[1];
    if (target.empty() || target.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != std::string::npos) {
        g_printerr("Unsupported camera node name\n"); return 2;
    }
    const int width = atoi(argv[2]), height = atoi(argv[3]);
    if (width <= 0 || height <= 0 || width > 8192 || height > 8192) return 2;
    int out_width = 1280, out_height = 960, fps = 15;
    const char* device = std::getenv("LOOPBACK_DEVICE");
    const bool front = device && strcmp(device, "/dev/video43") == 0;
    const bool planar = argc == 8;
    if (planar && device && !front && strcmp(device, "/dev/video42") != 0) return 2;
    if (planar) {
        auto parse = [](const char* value, int& result) {
            const char* end = value + strlen(value);
            const auto parsed = std::from_chars(value, end, result);
            return parsed.ec == std::errc{} && parsed.ptr == end;
        };
        if (!parse(argv[5], out_width) || !parse(argv[6], out_height) || !parse(argv[7], fps))
            return 2;
        const bool preview = fps == 15 && ((out_width == 1280 && out_height == 960) ||
                                           (front && out_width == 640 && out_height == 480));
        const bool wide = (out_width == 1920 && out_height == 1080) ||
                          (out_width == 3840 && out_height == 2160);
        const bool still = out_width == 3992 && out_height == 3000 && fps == 15;
        const bool native_mode = front
            ? fps == 30 && ((out_width == 1920 && out_height == 1080) ||
                            (out_width == 2320 && out_height == 1748))
            : still || (wide && (fps == 30 || fps == 60));
        if (!preview && !(native_mode && width == out_width && height == out_height)) return 2;
    }
    const uint64_t serial = camera_serial(target.c_str());
    if (!serial) { g_printerr("Configured native camera is unavailable or ambiguous\n"); return 1; }
    Producer producer;
    GError* error = nullptr;
    // A full contrast search needs more sensor samples than the 15 fps
    // Android preview consumes. Decimate before scaling the full-field image.
    const bool photo_preview = planar && fps == 15;
    const int source_fps = photo_preview && !front ? 30 : fps;
    const char* rate = "";
    if (!planar || photo_preview) {
        rate = " ! videorate drop-only=true max-rate=15 ! video/x-raw,framerate=15/1";
    } else if (front && width == 1920 && height == 1080) {
        // The IMX471 cropped readout runs at 57.8 Hz even with 30 Hz caps.
        // Keep newly captured frames on the requested Android cadence.
        rate = " ! videorate drop-only=true max-rate=30 ! video/x-raw,framerate=30/1";
    }
    const char* sink = planar ? "appsink name=relay sync=false emit-signals=true enable-last-sample=false max-buffers=1"
                              : "jpegenc quality=85 ! fdsink fd=1 sync=false";
    if (planar && !producer.open_output(front, out_width, out_height, fps)) {
        g_printerr("Could not claim the requested camera relay mode: %s\n", strerror(errno));
        return 1;
    }
    const char* relay_format = gst_video_format_to_string(producer.out_format);
    const char* colorimetry = planar ? "2:3:7:1" : "bt709";
    GstCaps* wanted = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "NV12",
        "width", G_TYPE_INT, width, "height", G_TYPE_INT, height,
        "framerate", GST_TYPE_FRACTION, source_fps, 1, "colorimetry", G_TYPE_STRING, colorimetry, nullptr);
    const bool direct = planar && width == out_width && height == out_height && out_width >= 1920 &&
                        advertises_nv12(serial, wanted);
    gchar* description;
    if (direct) {
        gchar* caps = gst_caps_to_string(wanted);
        description = g_strdup_printf("pipewiresrc name=camera target-object=%" G_GUINT64_FORMAT
                " ! %s%s ! %s", serial, caps, rate, sink);
        g_free(caps);
    } else {
        // Preserve full-field 4:3 preview and the RGB-only ISP route.
        description = g_strdup_printf(
            "pipewiresrc name=camera target-object=%" G_GUINT64_FORMAT
            " ! video/x-raw,format=RGBA,width=%d,height=%d,framerate=%d/1%s"
            " ! glupload ! glcolorscale ! video/x-raw(memory:GLMemory),format=RGBA,width=%d,height=%d,pixel-aspect-ratio=1/1"
            " ! glcolorconvert ! video/x-raw(memory:GLMemory),format=%s,colorimetry=%s"
            " ! gldownload ! video/x-raw,format=%s ! %s",
            serial, width, height, source_fps, rate, out_width, out_height, relay_format, colorimetry, relay_format, sink);
    }
    gst_caps_unref(wanted);
    if (planar) g_printerr("Camera relay %dx%d at %d: %s to %s\n", out_width, out_height, fps,
                           direct ? "native NV12" : "RGBA/GL", relay_format);
    producer.pipeline = gst_parse_launch(description, &error); g_free(description);
    if (error) { g_printerr("Camera pipeline construction failed: %s\n", error->message); g_error_free(error); return 1; }
    if (planar) {
        GstElement* sink = gst_bin_get_by_name(GST_BIN(producer.pipeline), "relay");
        g_signal_connect(sink, "new-sample", G_CALLBACK(Producer::write_sample), &producer);
        gst_object_unref(sink);
    }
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
