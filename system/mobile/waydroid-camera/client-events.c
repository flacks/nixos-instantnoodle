/* SPDX-License-Identifier: MIT
 * Copyright 2026 Jean Lucas <jean@4ray.co>
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* v4l2loopback's streaming-client API, from its pinned source. No pixels. */
#define CLIENT_USAGE (V4L2_EVENT_PRIVATE_START + 0x08E00000 + 1)

int main(int argc, char **argv)
{
    int planar = argc == 3 && strcmp(argv[2], "--planar") == 0;
    if (argc != 2 && !planar) return 2;
    int fd = open(argv[1], O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) { perror("camera event open"); return 1; }
    struct v4l2_event_subscription subscription = {
        .type = CLIENT_USAGE, .flags = V4L2_EVENT_SUB_FL_SEND_INITIAL
    };
    if (ioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &subscription) < 0) {
        perror("camera event subscribe"); close(fd); return 1;
    }
    struct pollfd event = { .fd = fd, .events = POLLPRI };
    for (;;) {
        int ready = poll(&event, 1, -1);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0 || (event.revents & (POLLERR | POLLHUP | POLLNVAL))) break;
        if (event.revents & POLLPRI) {
            struct v4l2_event value;
            if (ioctl(fd, VIDIOC_DQEVENT, &value) < 0) {
                if (errno == EAGAIN || errno == EINTR) continue;
                break;
            }
            if (value.type != CLIENT_USAGE) continue;
            uint32_t count;
            memcpy(&count, value.u.data, sizeof(count));
            if (count > 1) break;
            if (planar && count) {
                uint32_t mode[3];
                memcpy(mode, value.u.data + sizeof(count), sizeof(mode));
                printf("1 %u %u %u\n", mode[0], mode[1], mode[2]);
            } else {
                printf("%u\n", count);
            }
            if (fflush(stdout) == EOF) break;
        }
    }
    close(fd);
    return 1;
}
