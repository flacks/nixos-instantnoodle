/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "status.h"

int main(void)
{
    guint8 call[] = {1, 23, 5, 2, 1, 4, 0, 0};
    guint8 alert[] = {1, 23, 1};
    guint8 empty[] = {0};
    guint8 two[15] = {2, 23, 5, 2, 1, 4, 0, 0, 42, 4, 2, 1, 4, 0, 0};
    guint8 duplicate[] = {2, 23, 1, 23, 0};

#define CHECK(expected) g_assert_cmpstr(status(call, sizeof call, alert, sizeof alert), ==, expected)
    CHECK("ringing source=phone");
    alert[2] = 0;
    CHECK("ringing source=network");
    alert[2] = 2;
    CHECK("ringing source=unknown");
    alert[1]++;
    CHECK("ringing source=invalid");
    alert[1]--;
    alert[2] = 1;
    g_assert_cmpstr(status(call, 8, NULL, 0), ==, "ringing source=missing");
    g_assert_cmpstr(status(call, 8, empty, 1), ==, "ringing source=missing");
    g_assert_cmpstr(status(call, 8, duplicate, 5), ==, "ringing source=invalid");
    for (guint i = 0; i < sizeof call; i++)
        g_assert_cmpstr(status(call, i, alert, 3), ==, "invalid");
    for (guint i = 0; i < sizeof alert; i++)
        g_assert_cmpstr(status(call, 8, alert, i), ==, "ringing source=invalid");
    g_assert_cmpstr(status(NULL, 0, NULL, 0), ==, "invalid");
    g_assert_cmpstr(status(two, sizeof two, alert, 3), ==, "ignored");
    /* First call held. Test both call and alert array orders. */
    two[9] = QMI_VOICE_CALL_STATE_HOLD;
    guint8 held_first[] = {2, 42, 6, 2, 2, 4, 0, 0, 23, 5, 2, 1, 4, 0, 0};
    guint8 pair[] = {2, 42, 0, 23, 1};
    guint8 other[] = {1, 42, 1};
    g_assert_cmpstr(status(two, 15, pair, sizeof pair), ==, "ringing source=phone");
    g_assert_cmpstr(status(held_first, 15, alert, 3), ==, "ringing source=phone");
    g_assert_cmpstr(status(two, 15, other, 3), ==, "ringing source=missing");
    g_assert_cmpstr(status(held_first, 15, NULL, 0), ==, "ringing source=missing");
    g_assert_cmpstr(status(two, 15, duplicate, 5), ==, "ringing source=invalid");
    for (guint i = 0; i < sizeof pair; i++)
        g_assert_cmpstr(status(two, 15, pair, i), ==, "ringing source=invalid");
    pair[1] = 23;
    pair[3] = 42;
    g_assert_cmpstr(status(held_first, 15, pair, sizeof pair), ==, "ringing source=network");
    pair[3] = 3;
    g_assert_cmpstr(status(two, 15, pair, sizeof pair), ==, "ringing source=invalid");
    two[4] = QMI_VOICE_CALL_DIRECTION_MT;
    g_assert_cmpstr(status(two, 15, alert, 3), ==, "ignored");
    two[4] = QMI_VOICE_CALL_DIRECTION_MO;
    two[8] = 23;
    g_assert_cmpstr(status(two, 15, alert, 3), ==, "invalid");
    g_assert_cmpstr(status(empty, 1, alert, 3), ==, "idle");
    call[4] = 2;
    CHECK("ignored");
    call[4] = 1;
    call[2] = 1;
    CHECK("dialing");
    call[2] = 3;
    CHECK("active");
    call[2] = 10;
    CHECK("ignored");
    call[2] = 9;
    CHECK("ended");
    /* Read only the outgoing leg. The held leg has different media flags. */
    guint8 audio[] = {2, 42, 3,0,0,0,0,0,0,0, 23, 2,0,0,0,0,0,0,0};
    guint8 media[] = {1, 23, 2,0,0,0};
    g_assert_cmpstr(media_state(held_first, 15, media, sizeof media, TRUE), ==, "paused");
    g_assert_cmpstr(media_state(held_first, 15, audio, sizeof audio, FALSE), ==, "rx");
    g_assert_cmpstr(media_state(held_first, 15, NULL, 0, FALSE), ==, "missing");
    g_assert_cmpstr(media_state(held_first, 14, audio, sizeof audio, FALSE), ==, "invalid");
    for (guint i = 0; i < sizeof audio; i++)
        g_assert_cmpstr(media_state(held_first, 15, audio, i, FALSE), ==, "invalid");
    media[1] = 42;
    g_assert_cmpstr(media_state(held_first, 15, media, sizeof media, TRUE), ==, "missing");
    media[1] = 23;
    for (guint i = 0; i < 5; i++) {
        const char *directions[] = {"none", "tx", "rx", "both", "unknown"};
        const char *states[] = {"ok", "retry", "paused", "unready", "unknown"};
        audio[11] = media[2] = i;
        g_assert_cmpstr(media_state(held_first, 15, audio, sizeof audio, FALSE), ==, directions[i]);
        g_assert_cmpstr(media_state(held_first, 15, media, sizeof media, TRUE), ==, states[i]);
    }
    audio[11] = 3;
    audio[18] = 1;
    g_assert_cmpstr(media_state(held_first, 15, audio, sizeof audio, FALSE), ==, "unknown");
    audio[18] = 0;
    audio[1] = 23;
    g_assert_cmpstr(media_state(held_first, 15, audio, sizeof audio, FALSE), ==, "invalid");
    audio[1] = 33;
    g_assert_cmpstr(media_state(held_first, 15, audio, sizeof audio, FALSE), ==, "invalid");
    audio[0] = 1;
    audio[1] = 23;
    call[2] = QMI_VOICE_CALL_STATE_CONVERSATION;
    g_assert_cmpstr(media_state(call, 8, audio, 10, FALSE), ==, "both");
    call[4] = QMI_VOICE_CALL_DIRECTION_MT;
    g_assert_cmpstr(media_state(call, 8, audio, 10, FALSE), ==, "ignored");
    g_print("ringback status fixtures passed\n");
    return 0;
}
