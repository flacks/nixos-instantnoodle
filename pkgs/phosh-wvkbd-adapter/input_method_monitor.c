/*
 * Copyright (C) 2026 Jean Lucas
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

#include "input-method-client-protocol.h"

static struct wl_seat* seat;
static struct zwp_input_method_manager_v2* manager;
static bool pending_active;
static bool activation_changed;
static bool running = true;

static void handle_activate(void* data, struct zwp_input_method_v2* input_method) {
    (void)data;
    (void)input_method;
    pending_active = true;
    activation_changed = true;
}

static void handle_deactivate(void* data, struct zwp_input_method_v2* input_method) {
    (void)data;
    (void)input_method;
    pending_active = false;
    activation_changed = true;
}

static void handle_surrounding_text(void* data, struct zwp_input_method_v2* input_method,
                                    const char* text, uint32_t cursor, uint32_t anchor) {
    (void)data;
    (void)input_method;
    (void)text;
    (void)cursor;
    (void)anchor;
}

static void handle_text_change_cause(void* data, struct zwp_input_method_v2* input_method,
                                     uint32_t cause) {
    (void)data;
    (void)input_method;
    (void)cause;
}

static void handle_content_type(void* data, struct zwp_input_method_v2* input_method, uint32_t hint,
                                uint32_t purpose) {
    (void)data;
    (void)input_method;
    (void)hint;
    (void)purpose;
}

static void handle_done(void* data, struct zwp_input_method_v2* input_method) {
    (void)data;
    (void)input_method;
    if (!activation_changed)
        return;
    activation_changed = false;
    puts(pending_active ? "active" : "inactive");
    fflush(stdout);
}

static void handle_unavailable(void* data, struct zwp_input_method_v2* input_method) {
    (void)data;
    (void)input_method;
    fputs("input method unavailable\n", stderr);
    running = false;
}

static const struct zwp_input_method_v2_listener input_method_listener = {
    .activate = handle_activate,
    .deactivate = handle_deactivate,
    .surrounding_text = handle_surrounding_text,
    .text_change_cause = handle_text_change_cause,
    .content_type = handle_content_type,
    .done = handle_done,
    .unavailable = handle_unavailable,
};

static void registry_global(void* data, struct wl_registry* registry, uint32_t name,
                            const char* interface, uint32_t version) {
    (void)data;
    (void)version;
    if (strcmp(interface, wl_seat_interface.name) == 0) {
        seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    } else if (strcmp(interface, zwp_input_method_manager_v2_interface.name) == 0) {
        manager = wl_registry_bind(registry, name, &zwp_input_method_manager_v2_interface, 1);
    }
}

static void registry_global_remove(void* data, struct wl_registry* registry, uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

int main(void) {
    struct wl_display* display = wl_display_connect(NULL);
    if (!display) {
        fputs("failed to connect to Wayland display\n", stderr);
        return EXIT_FAILURE;
    }

    struct wl_registry* registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    if (wl_display_roundtrip(display) < 0 || !seat || !manager) {
        fputs("input-method-v2 or seat unavailable\n", stderr);
        return EXIT_FAILURE;
    }

    struct zwp_input_method_v2* input_method =
        zwp_input_method_manager_v2_get_input_method(manager, seat);
    zwp_input_method_v2_add_listener(input_method, &input_method_listener, NULL);

    while (running && wl_display_dispatch(display) >= 0) {
    }

    zwp_input_method_v2_destroy(input_method);
    zwp_input_method_manager_v2_destroy(manager);
    wl_seat_destroy(seat);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return running ? EXIT_FAILURE : EXIT_SUCCESS;
}
