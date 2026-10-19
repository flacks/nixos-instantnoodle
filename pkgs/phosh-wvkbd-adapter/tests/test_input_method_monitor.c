/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned int event_count;
static const char *last_event;

static int record_event(const char *text)
{
    event_count++;
    last_event = text;
    return 0;
}

#define puts record_event
#define main monitor_main
#include "../input_method_monitor.c"
#undef main
#undef puts

int main(void)
{
    handle_done(NULL, NULL);
    assert(event_count == 0);

    handle_activate(NULL, NULL);
    handle_done(NULL, NULL);
    assert(event_count == 1 && strcmp(last_event, "active") == 0);

    /* A new field or a second tap must reopen a manually dismissed keyboard. */
    handle_activate(NULL, NULL);
    handle_done(NULL, NULL);
    assert(event_count == 2 && strcmp(last_event, "active") == 0);

    /* A batched focus transfer must not briefly hide the keyboard. */
    handle_deactivate(NULL, NULL);
    handle_activate(NULL, NULL);
    handle_done(NULL, NULL);
    assert(event_count == 3 && strcmp(last_event, "active") == 0);

    /* Content updates alone must respect a manual dismissal. */
    handle_done(NULL, NULL);
    assert(event_count == 3);

    handle_deactivate(NULL, NULL);
    handle_done(NULL, NULL);
    assert(event_count == 4 && strcmp(last_event, "inactive") == 0);
    return 0;
}
