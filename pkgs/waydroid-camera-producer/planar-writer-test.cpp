#include "planar-writer.h"
#include <cstdio>
#include <sys/socket.h>
#include <fcntl.h>
#include <cassert>

static void check_layout(GstVideoFormat input, GstVideoFormat output, bool padded, bool separate) {
    const bool nv12 = input == GST_VIDEO_FORMAT_NV12;
    const int planes = nv12 ? 2 : 3;
    constexpr int width = 8, height = 4;
    GstVideoInfo info;
    gst_video_info_set_format(&info, input, width, height);
    gsize offsets[GST_VIDEO_MAX_PLANES]{};
    gint strides[GST_VIDEO_MAX_PLANES]{};
    GstBuffer* buffer = gst_buffer_new();
    size_t bytes = 0;
    for (int p = 0; p < planes; ++p) {
        int rows = p ? height / 2 : height;
        strides[p] = (p && !nv12 ? width / 2 : width) + (padded ? 4 : 0);
        offsets[p] = bytes;
        size_t plane_size = strides[p] * rows;
        if (separate) gst_buffer_append_memory(buffer, gst_allocator_alloc(nullptr, plane_size, nullptr));
        bytes += plane_size;
    }
    if (!separate) gst_buffer_append_memory(buffer, gst_allocator_alloc(nullptr, bytes, nullptr));
    gst_buffer_add_video_meta_full(buffer, GST_VIDEO_FRAME_FLAG_NONE, input,
                                   width, height, planes, offsets, strides);
    GstVideoFrame frame{};
    assert(gst_video_frame_map(&frame, &info, buffer, GST_MAP_READWRITE));
    uint8_t value = 0;
    for (int p = 0; p < planes; ++p) {
        auto* dst = static_cast<uint8_t*>(GST_VIDEO_FRAME_PLANE_DATA(&frame, p));
        for (int row = 0; row < (p ? height / 2 : height); ++row)
            for (int col = 0; col < (p && !nv12 ? width / 2 : width); ++col)
                dst[row * strides[p] + col] = ++value;
    }
    int fd[2];
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0, fd) == 0);
    std::vector<uint8_t> packed;
    assert(!write_planar_frame(fd[0], frame, 16, height, packed));
    assert(write_planar_frame(fd[0], frame, width, height, packed, output));
    assert(packed.empty() == (!padded && !separate && input == output));
    uint8_t packet[48];
    assert(recv(fd[1], packet, sizeof(packet), MSG_TRUNC) == sizeof(packet));
    for (size_t i = 0; i < sizeof(packet); ++i) {
        size_t src = i;
        if (input != output && i >= 32)
            src = i < 40 ? 32 + 2 * (i - 32) : 33 + 2 * (i - 40);
        assert(packet[i] == src + 1);
    }
    assert(recv(fd[1], packet, sizeof(packet), 0) < 0 && errno == EAGAIN);
    close(fd[0]); close(fd[1]);
    gst_video_frame_unmap(&frame);
    gst_buffer_unref(buffer);
}

int main() {
    gst_init(nullptr, nullptr);
    for (bool padded : { false, true }) {
        for (bool separate : { false, true }) {
            check_layout(GST_VIDEO_FORMAT_I420, GST_VIDEO_FORMAT_I420, padded, separate);
            check_layout(GST_VIDEO_FORMAT_NV12, GST_VIDEO_FORMAT_NV12, padded, separate);
            check_layout(GST_VIDEO_FORMAT_NV12, GST_VIDEO_FORMAT_I420, padded, separate);
        }
    }
    // The binned rear still must be one complete V4L2 write.
    GstVideoInfo largeInfo;
    gst_video_info_set_format(&largeInfo, GST_VIDEO_FORMAT_NV12, 3992, 3000);
    GstBuffer* largeBuffer = gst_buffer_new_allocate(nullptr, largeInfo.size, nullptr);
    GstVideoFrame largeFrame{};
    assert(gst_video_frame_map(&largeFrame, &largeInfo, largeBuffer, GST_MAP_READ));
    std::vector<uint8_t> intermediate;
    FILE* output = tmpfile();
    assert(output && write_planar_frame(fileno(output), largeFrame, 3992, 3000, intermediate, GST_VIDEO_FORMAT_NV12));
    assert(lseek(fileno(output), 0, SEEK_END) == 17964000);
    fclose(output);
    gst_video_frame_unmap(&largeFrame);
    gst_buffer_unref(largeBuffer);
    // A partial device write represents one damaged frame. Never append a second.
    int fd[2];
    const int capacity = sysconf(_SC_PAGESIZE);
    assert(pipe2(fd, O_NONBLOCK) == 0 && fcntl(fd[0], F_SETPIPE_SZ, capacity) == capacity);
    GstVideoInfo info;
    gst_video_info_set_format(&info, GST_VIDEO_FORMAT_I420, 256, 256);
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, info.size, nullptr);
    GstVideoFrame frame{};
    assert(gst_video_frame_map(&frame, &info, buffer, GST_MAP_READ));
    std::vector<uint8_t> packed;
    assert(!write_planar_frame(fd[1], frame, 256, 256, packed) && errno == EIO);
    close(fd[1]);
    assert(!write_planar_frame(fd[1], frame, 256, 256, packed) && errno == EBADF);
    std::vector<uint8_t> fragment(capacity);
    assert(read(fd[0], fragment.data(), fragment.size()) == capacity);
    assert(read(fd[0], fragment.data(), fragment.size()) == 0);
    close(fd[0]);
    gst_video_frame_unmap(&frame);
    gst_buffer_unref(buffer);
}
