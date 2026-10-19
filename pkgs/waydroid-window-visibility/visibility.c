/* SPDX-License-Identifier: MIT */
/* Observe only. Never retain or print application names or window titles. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <unistd.h>
#include <wayland-client.h>
#include "foreign-toplevel-client-protocol.h"

enum visibility { UNKNOWN, VISIBLE, HIDDEN };
struct flags {
    bool app_known, android, state_known, active, minimized, maximized, fullscreen, on_output;
    bool has_parent;
};
struct app;
struct tracked_window {
    struct wl_list link;
    struct app *app;
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    struct flags pending, current;
    bool ready;
};
struct app {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_output *output;
    struct zwlr_foreign_toplevel_manager_v1 *manager;
    struct wl_list windows;
    uint32_t manager_name, manager_version, output_name, output_count;
    bool initialized, running;
    int last;
};

static enum visibility visibility(const struct app *app)
{
    const struct tracked_window *window;
    bool android = false, incomplete = false;
    wl_list_for_each(window, &app->windows, link) {
        const struct flags *f = &window->current;
        if (!window->ready || !f->state_known) { incomplete = true; continue; }
        if (f->android) {
            android = true;
            if (f->active) return VISIBLE;
        } else if (f->active && !f->app_known) incomplete = true;
    }
    if (!android || incomplete) return UNKNOWN;
    wl_list_for_each(window, &app->windows, link) {
        const struct flags *f = &window->current;
        if (!f->android || f->minimized) continue;
        bool covered = false;
        /* Focus alone is not occlusion. On one output, a maximized native
         * toplevel covers the shared work area; fullscreen Android requires
         * a fullscreen cover. Multiple outputs and transients stay awake. */
        if (app->manager_version >= 3 && app->output_count == 1 &&
            f->on_output && (f->maximized || f->fullscreen)) {
            const struct tracked_window *other;
            wl_list_for_each(other, &app->windows, link) {
                const struct flags *cover = &other->current;
                if (cover->app_known && !cover->android && cover->active && !cover->minimized &&
                    cover->on_output && !cover->has_parent &&
                    (cover->fullscreen || (!f->fullscreen && cover->maximized))) covered = true;
            }
        }
        if (!covered) return UNKNOWN;
    }
    return HIDDEN;
}

static void publish(struct app *app)
{
    if (!app->initialized) return;
    enum visibility state = visibility(app);
    if (app->last == (int)state) return;
    app->last = state;
    puts(state == VISIBLE ? "visible" : state == HIDDEN ? "hidden" : "unknown");
    fflush(stdout);
}

static void title(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, const char *text)
{ (void)data; (void)handle; (void)text; }
static void app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, const char *id)
{
    (void)handle;
    struct tracked_window *window = data;
    window->pending.app_known = id && id[0];
    window->pending.android = id && strcmp(id, "Waydroid") == 0;
}
static void output_enter(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *out)
{
    (void)handle;
    struct tracked_window *window = data;
    if (out && out == window->app->output) window->pending.on_output = true;
}
static void output_leave(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *out)
{
    (void)handle;
    struct tracked_window *window = data;
    if (out && out == window->app->output) window->pending.on_output = false;
}
static void state(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_array *states)
{
    (void)handle;
    struct tracked_window *window = data;
    window->pending.active = window->pending.minimized = false;
    window->pending.maximized = window->pending.fullscreen = false;
    window->pending.state_known = states && states->size % sizeof(uint32_t) == 0;
    if (!window->pending.state_known) return;
    uint32_t *value;
    wl_array_for_each(value, states) {
        if (*value == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) window->pending.active = true;
        if (*value == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) window->pending.minimized = true;
        if (*value == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED) window->pending.maximized = true;
        if (*value == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN) window->pending.fullscreen = true;
    }
}
static void done(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    (void)handle;
    struct tracked_window *window = data;
    window->current = window->pending;
    window->ready = true;
    publish(window->app);
}
static void closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    struct tracked_window *window = data;
    struct app *app = window->app;
    wl_list_remove(&window->link);
    zwlr_foreign_toplevel_handle_v1_destroy(handle);
    free(window);
    publish(app);
}
static void parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle,
                   struct zwlr_foreign_toplevel_handle_v1 *parent_handle)
{ (void)handle; ((struct tracked_window *)data)->pending.has_parent = parent_handle != NULL; }
static const struct zwlr_foreign_toplevel_handle_v1_listener window_listener = {
    .title = title, .app_id = app_id, .output_enter = output_enter, .output_leave = output_leave,
    .state = state, .done = done, .closed = closed, .parent = parent,
};

static void toplevel(void *data, struct zwlr_foreign_toplevel_manager_v1 *manager,
                     struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    (void)manager;
    struct app *app = data;
    struct tracked_window *window = calloc(1, sizeof(*window));
    if (!window) { app->running = false; return; }
    window->app = app;
    window->handle = handle;
    wl_list_insert(&app->windows, &window->link);
    zwlr_foreign_toplevel_handle_v1_add_listener(handle, &window_listener, window);
    publish(app);
}
static void finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *manager)
{ (void)manager; ((struct app *)data)->running = false; }
static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = {
    .toplevel = toplevel, .finished = finished,
};
static void geometry(void *data, struct wl_output *out, int32_t x, int32_t y,
                     int32_t width, int32_t height, int32_t subpixel,
                     const char *make, const char *model, int32_t transform)
{
    (void)data; (void)out; (void)x; (void)y; (void)width; (void)height;
    (void)subpixel; (void)make; (void)model; (void)transform;
}
static void mode(void *data, struct wl_output *out, uint32_t flags,
                 int32_t width, int32_t height, int32_t refresh)
{ (void)data; (void)out; (void)flags; (void)width; (void)height; (void)refresh; }
static const struct wl_output_listener output_listener = {.geometry = geometry, .mode = mode};
static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version)
{
    struct app *app = data;
    if (strcmp(interface, wl_output_interface.name) == 0) {
        app->output_count++;
        if (app->initialized) { app->running = false; return; }
        if (!app->output) {
            app->output = wl_registry_bind(registry, name, &wl_output_interface, 1);
            app->output_name = name;
            wl_output_add_listener(app->output, &output_listener, app);
        }
    } else if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0 && !app->manager_name) {
        app->manager_name = name;
        app->manager_version = version < 3 ? version : 3;
    }
}
static void global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)registry;
    struct app *app = data;
    /* Re-enumerate after topology changes rather than reuse stale membership. */
    if (name == app->manager_name || name == app->output_name || app->output_count > 1)
        app->running = false;
}
static const struct wl_registry_listener registry_listener = {global, global_remove};

int main(void)
{
    /* Do not leave an observer behind if its Python owner is killed. */
    pid_t owner = getppid();
    if (owner == 1 || prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != owner) return 1;
    struct app app = {.running = true, .last = -1};
    wl_list_init(&app.windows);
    app.display = wl_display_connect(NULL);
    if (!app.display) { puts("unknown"); return 1; }
    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    if (wl_display_roundtrip(app.display) < 0 || !app.manager_name) app.running = false;
    if (app.running) {
        /* Bind outputs first so initial toplevel output_enter events refer to
         * resources this client already owns. */
        app.manager = wl_registry_bind(app.registry, app.manager_name,
                                      &zwlr_foreign_toplevel_manager_v1_interface, app.manager_version);
        zwlr_foreign_toplevel_manager_v1_add_listener(app.manager, &manager_listener, &app);
        if (wl_display_roundtrip(app.display) < 0) app.running = false;
    }
    app.initialized = true;
    if (app.running) publish(&app);
    while (app.running && wl_display_dispatch(app.display) >= 0) {}
    puts("unknown");
    struct tracked_window *window, *next;
    wl_list_for_each_safe(window, next, &app.windows, link) {
        wl_list_remove(&window->link);
        zwlr_foreign_toplevel_handle_v1_destroy(window->handle);
        free(window);
    }
    if (app.manager) zwlr_foreign_toplevel_manager_v1_destroy(app.manager);
    if (app.output) wl_output_destroy(app.output);
    wl_registry_destroy(app.registry);
    wl_display_disconnect(app.display);
    return 1;
}
