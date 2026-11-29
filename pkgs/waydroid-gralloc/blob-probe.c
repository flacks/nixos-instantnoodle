// Exercise the actual Android allocator and mapper, including DMA-BUF import.
#include <android/hardware_buffer.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

static int roundtrip(uint32_t bytes) {
    const uint64_t camera_write = 0x20000; // GRALLOC_USAGE_HW_CAMERA_WRITE
    AHardwareBuffer_Desc desc = {
        .width = bytes, .height = 1, .layers = 1,
        .format = AHARDWAREBUFFER_FORMAT_BLOB,
        .usage = camera_write | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
                 AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN,
    };
    AHardwareBuffer *original = NULL, *received = NULL;
    void *data = NULL;
    int sockets[2] = {-1, -1};
    int result = 1;

#define CHECK(call) do { \
    int status = (call); \
    if (status) { \
        fprintf(stderr, "%u bytes: %s returned %d\n", bytes, #call, status); \
        goto done; \
    } \
} while (0)

    CHECK(AHardwareBuffer_allocate(&desc, &original));
    CHECK(AHardwareBuffer_lock(original, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, NULL, &data));
    for (uint32_t i = 0; i < bytes; ++i)
        ((uint8_t *)data)[i] = (uint8_t)(i ^ (i >> 12));
    CHECK(AHardwareBuffer_unlock(original, NULL));

    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
    CHECK(AHardwareBuffer_sendHandleToUnixSocket(original, sockets[0]));
    CHECK(AHardwareBuffer_recvHandleFromUnixSocket(sockets[1], &received));
    AHardwareBuffer_release(original);
    original = NULL;

    AHardwareBuffer_describe(received, &desc);
    if (desc.width != bytes || desc.height != 1 || desc.stride != bytes ||
        desc.format != AHARDWAREBUFFER_FORMAT_BLOB) {
        fprintf(stderr, "%u bytes: received %ux%u format %u stride %u\n",
                bytes, desc.width, desc.height, desc.format, desc.stride);
        goto done;
    }
    CHECK(AHardwareBuffer_lock(received, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, NULL, &data));
    uint32_t i = 0;
    while (i < bytes && ((uint8_t *)data)[i] == (uint8_t)(i ^ (i >> 12))) ++i;
    CHECK(AHardwareBuffer_unlock(received, NULL));
    if (i != bytes) {
        fprintf(stderr, "%u bytes: mismatch at offset %u\n", bytes, i);
        goto done;
    }
    printf("BLOB %u bytes, logical stride %u, imported contents verified\n", bytes, desc.stride);
    result = 0;
done:
    if (sockets[0] >= 0) close(sockets[0]);
    if (sockets[1] >= 0) close(sockets[1]);
    if (original) AHardwareBuffer_release(original);
    if (received) AHardwareBuffer_release(received);
    return result;
}

int main(void) {
    return roundtrip(64) || roundtrip(2680914) || roundtrip(16588800) || roundtrip(23952000);
}
