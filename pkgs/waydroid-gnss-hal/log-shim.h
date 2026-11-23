/* The NDK sysroot has no liblog headers; declare the two symbols used here. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

enum android_LogPriority {
  ANDROID_LOG_INFO = 4,
  ANDROID_LOG_WARN = 5,
  ANDROID_LOG_ERROR = 6,
};

int __android_log_print(int priority, const char *tag, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, "gnss-waydroid", __VA_ARGS__)

#ifdef __cplusplus
}
#endif
