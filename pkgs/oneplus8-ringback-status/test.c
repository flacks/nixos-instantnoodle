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
    g_print("ringback status fixtures passed\n");
    return 0;
}
