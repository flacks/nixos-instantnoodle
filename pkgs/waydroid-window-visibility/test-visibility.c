/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "foreign-toplevel-client-protocol.h"
static unsigned int events, destroyed;
static const char *last_event;
static int record(const char *value) { events++; last_event = value; return 0; }
#define puts record
#define main observer_main
#define zwlr_foreign_toplevel_handle_v1_destroy(handle) ((void)(handle), destroyed++)
#include "visibility.c"
#undef puts
#undef main
#undef zwlr_foreign_toplevel_handle_v1_destroy

static void configure(struct tracked_window *window, const char *id, bool active, bool minimized,
                      bool maximized, bool fullscreen)
{
    uint32_t values[4];
    struct wl_array flags = {.data = values};
    size_t count = 0;
    if (active) values[count++] = ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED;
    if (minimized) values[count++] = ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED;
    if (maximized) values[count++] = ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED;
    if (fullscreen) values[count++] = ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN;
    flags.size = count * sizeof(uint32_t);
    app_id(window, NULL, id);
    state(window, NULL, &flags);
    done(window, NULL);
}

int main(void)
{
    /* Fake output identity, never dereferenced by window callbacks. */
    struct wl_output *out = (struct wl_output *)&events;
    struct app app = {.last = -1, .manager_version = 3, .output = out, .output_count = 1, .output_name = 7, .running = true};
    wl_list_init(&app.windows);
    struct tracked_window android = {.app = &app}, native = {.app = &app};
    wl_list_insert(&app.windows, &android.link);
    publish(&app);
    assert(events == 0); /* No incomplete initial enumeration is published. */
    app.initialized = true;
    publish(&app);
    assert(visibility(&app) == UNKNOWN && strcmp(last_event, "unknown") == 0);
    output_enter(&android, NULL, out);
    configure(&android, "Waydroid", true, false, true, false);
    assert(visibility(&app) == VISIBLE && strcmp(last_event, "visible") == 0);

    struct wl_array empty = {0};
    state(&android, NULL, &empty);
    assert(visibility(&app) == VISIBLE); /* Fields commit only at done. */
    done(&android, NULL);
    assert(visibility(&app) == UNKNOWN);
    wl_list_insert(&app.windows, &native.link);
    output_enter(&native, NULL, out);
    configure(&native, "org.example.Native", true, false, false, false);
    assert(visibility(&app) == UNKNOWN); /* Floating focus is not coverage. */
    configure(&android, "Waydroid", false, false, true, false);
    assert(visibility(&app) == UNKNOWN);
    configure(&native, "org.example.Native", true, false, true, false);
    assert(visibility(&app) == HIDDEN && strcmp(last_event, "hidden") == 0);

    unsigned int before = events;
    title(&native, NULL, "private text which must be ignored");
    assert(events == before && visibility(&app) == HIDDEN);
    app.manager_version = 2;
    assert(visibility(&app) == UNKNOWN); /* Older servers cannot report transient parents. */
    app.manager_version = 3;
    app.output_count = 2;
    assert(visibility(&app) == UNKNOWN); /* Other displays can still show Android. */
    app.output_count = 1;
    output_leave(&native, NULL, out);
    assert(visibility(&app) == HIDDEN); /* Output changes are also batched. */
    done(&native, NULL);
    assert(visibility(&app) == UNKNOWN);
    output_enter(&native, NULL, out);
    done(&native, NULL);
    assert(visibility(&app) == HIDDEN);
    parent(&native, NULL, (struct zwlr_foreign_toplevel_handle_v1 *)&android);
    done(&native, NULL);
    assert(visibility(&app) == UNKNOWN); /* Transient parents may remain visible. */
    parent(&native, NULL, NULL);
    done(&native, NULL);
    configure(&android, "Waydroid", false, false, false, true);
    assert(visibility(&app) == UNKNOWN); /* Maximized does not cover fullscreen edges. */
    configure(&native, "org.example.Native", true, false, false, true);
    assert(visibility(&app) == HIDDEN);
    configure(&android, "Waydroid", true, false, true, false);
    assert(visibility(&app) == VISIBLE); /* Awake wins overlapping activation events. */
    configure(&native, "org.example.Native", false, false, true, false);
    configure(&android, "Waydroid", false, true, false, false);
    assert(visibility(&app) == HIDDEN);
    configure(&native, NULL, true, false, true, false);
    assert(visibility(&app) == UNKNOWN); /* Unknown active app cannot authorize sleep. */
    configure(&native, "org.example.Native", true, false, true, false);
    struct wl_array malformed = {.size = 1};
    state(&android, NULL, &malformed);
    done(&android, NULL);
    assert(visibility(&app) == UNKNOWN);
    configure(&android, "Waydroid", false, false, true, false);
    assert(visibility(&app) == HIDDEN);
    output_leave(&android, NULL, out);
    done(&android, NULL);
    assert(visibility(&app) == UNKNOWN); /* No output evidence, no coverage proof. */
    configure(&android, "org.example.Renamed", false, false, true, false);
    assert(visibility(&app) == UNKNOWN);

    wl_list_remove(&android.link);
    struct tracked_window *last = calloc(1, sizeof(*last));
    assert(last);
    last->app = &app;
    wl_list_insert(&app.windows, &last->link);
    output_enter(last, NULL, out);
    configure(last, "Waydroid", false, false, true, false);
    assert(visibility(&app) == HIDDEN);
    closed(last, NULL);
    assert(destroyed == 1 && visibility(&app) == UNKNOWN);
    assert(strcmp(last_event, "unknown") == 0);
    global_remove(&app, NULL, 7);
    assert(!app.running); /* Re-enumerate topology instead of keeping stale output state. */
    puts("PASS: batched coverage, uncertainty, privacy, topology and closed-window release");
    return 0;
}
