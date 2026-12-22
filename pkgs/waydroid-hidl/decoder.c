// Isolated Android 13 decoder smoke test. No audio sink, media files or user input.
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <stdbool.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static bool decode(void) {
    // AAC-LC, 48 kHz mono. One silent access unit from FFmpeg's anullsrc.
    const unsigned char config[] = {0x11, 0x88};
    const unsigned char silence[] = {0x01, 0x18, 0x20, 0x07};
    AMediaFormat *format = AMediaFormat_new();
    if (!format) return false;
    AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, "audio/mp4a-latm");
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_CHANNEL_COUNT, 1);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_SAMPLE_RATE, 48000);
    AMediaFormat_setBuffer(format, "csd-0", config, sizeof(config));

    AMediaCodec *codec = AMediaCodec_createCodecByName("OMX.google.aac.decoder");
    bool started = false, end = false;
    int sent = 0;
    int64_t bytes = 0;
    if (!codec) goto done;
    if (AMediaCodec_configure(codec, format, NULL, NULL, 0) != AMEDIA_OK) goto done;
    if (AMediaCodec_start(codec) != AMEDIA_OK) goto done;
    started = true;
    for (int tries = 0; tries < 100 && !end; tries++) {
        if (sent < 5) {
            ssize_t in = AMediaCodec_dequeueInputBuffer(codec, 10000);
            if (in >= 0) {
                size_t capacity = 0;
                unsigned char *buf = AMediaCodec_getInputBuffer(codec, in, &capacity);
                if (!buf || capacity < sizeof(silence)) goto done;
                memcpy(buf, silence, sizeof(silence));
                bool last = sent == 4;
                if (AMediaCodec_queueInputBuffer(codec, in, 0, last ? 0 : sizeof(silence),
                        sent * 1024000LL / 48, last ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0)
                        != AMEDIA_OK) goto done;
                sent++;
            } else if (in != AMEDIACODEC_INFO_TRY_AGAIN_LATER) goto done;
        }
        AMediaCodecBufferInfo info = {0};
        ssize_t out = AMediaCodec_dequeueOutputBuffer(codec, &info, 10000);
        if (out >= 0) {
            if (AMediaCodec_releaseOutputBuffer(codec, out, false) != AMEDIA_OK) goto done;
            bytes += info.size;
            end = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
        } else if (out != AMEDIACODEC_INFO_TRY_AGAIN_LATER &&
                   out != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED &&
                   out != AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) goto done;
    }
done:
    AMediaFormat_delete(format);
    bool ok = started && end && sent == 5 && bytes == 8192;
    if (started && AMediaCodec_stop(codec) != AMEDIA_OK) ok = false;
    if (codec && AMediaCodec_delete(codec) != AMEDIA_OK) ok = false;
    return ok;
}

static bool verify_mapping(void) {
    // Report the actual library used, without printing any other mappings.
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) return false;
    char line[1024];
    int count = 0;
    while (fgets(line, sizeof(line), maps)) {
        char *path = strchr(line, '/');
        if (path && strstr(path, "/libhidlbase.so\n") && strstr(line, " r-xp ")) {
            printf("library=%s", path);
            count++;
        }
    }
    fclose(maps);
    return count == 1;
}

// Two clients in the same process share the service-manager lookup.
enum { rounds = 12 };

static void *run(void *result) {
    int *completed = result;
    for (; *completed < rounds; ++*completed) {
        if (!decode()) break;
    }
    return NULL;
}

int main(void) {
    setbuf(stdout, NULL);
    if (getuid() != 2000 || !verify_mapping()) return 1;
    int first = 0, second = 0;
    pthread_t worker;
    if (pthread_create(&worker, NULL, run, &second)) return 2;
    run(&first);
    if (pthread_join(worker, NULL)) return 3;
    printf("decoded_and_released=%d,%d\n", first, second);
    return first == rounds && second == rounds ? 0 : 4;
}
