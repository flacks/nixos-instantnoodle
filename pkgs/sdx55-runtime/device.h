// SPDX-License-Identifier: MIT
#ifndef SDX55_RUNTIME_DEVICE_H
#define SDX55_RUNTIME_DEVICE_H

#include <assert.h>
#include <stdio.h>
#include <string.h>

// Device-tree compatible is a NUL-separated string list, not a hostname.
// Require exact board and SoC tokens and reject a malformed/truncated list.
static int supported_device(const unsigned char *bytes, size_t size)
{
    int board = 0, soc = 0;
    while (size) {
        const unsigned char *end = memchr(bytes, 0, size);
        if (!end || end == bytes) return 0;
        size_t len = (size_t)(end - bytes);
        board |= len == sizeof("oneplus,instantnoodle") - 1 &&
                 !memcmp(bytes, "oneplus,instantnoodle", len);
        soc |= len == sizeof("qcom,sm8250") - 1 &&
               !memcmp(bytes, "qcom,sm8250", len);
        bytes += len + 1;
        size -= len + 1;
    }
    return board && soc;
}

static int require_supported_device(void)
{
    unsigned char bytes[4096];
    FILE *file = fopen("/sys/firmware/devicetree/base/compatible", "rb");
    if (!file) {
        perror("Cannot read SDX55 host device-tree identity");
        return -1;
    }
    size_t size = fread(bytes, 1, sizeof(bytes), file);
    int valid = !ferror(file) && size < sizeof(bytes) &&
                supported_device(bytes, size);
    if (fclose(file)) valid = 0;
    if (!valid) {
        fputs("Refusing: runtime firmware requires OnePlus 8 / SM8250\n", stderr);
        return -1;
    }
    return 0;
}

static void device_tests(void)
{
    static const unsigned char good[] = "oneplus,instantnoodle\0qcom,kona\0qcom,sm8250";
    assert(supported_device(good, sizeof(good)));
    for (size_t size = 0; size < sizeof(good); size++)
        assert(!supported_device(good, size));
    static const unsigned char reordered[] = "qcom,sm8250\0oneplus,instantnoodle";
    assert(supported_device(reordered, sizeof(reordered)));
    static const unsigned char other_board[] = "oneplus,kebab\0qcom,kona\0qcom,sm8250";
    assert(!supported_device(other_board, sizeof(other_board)));
    static const unsigned char suffix[] = "oneplus,instantnoodlep\0qcom,sm8250";
    assert(!supported_device(suffix, sizeof(suffix)));
    static const unsigned char other_soc[] = "oneplus,instantnoodle\0qcom,sm8350";
    assert(!supported_device(other_soc, sizeof(other_soc)));
    static const unsigned char malformed[] = "oneplus,instantnoodle\0qcom,sm8250\0\0";
    assert(!supported_device(malformed, sizeof(malformed)));
    puts("device tests passed: exact OnePlus 8/SM8250, alternate order, wrong board/SoC, truncation");
}
#endif
