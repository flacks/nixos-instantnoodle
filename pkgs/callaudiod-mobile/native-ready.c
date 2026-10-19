/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "native-ready.h"

typedef struct {
    pa_context *context;
    pa_operation *operation;
    guint32 card;
    char *profile;
    char *verb;
    GHashTable *sink_ports;
    GHashTable *source_ports;
    char *sink_port;
    char *source_port;
    CadNativeReady *ready;
    guint sinks;
    guint sources;
    guint timer;
    gint64 deadline;
    gboolean card_valid;
    gboolean recheck;
    gboolean retry;
} ReadyState;

void cad_native_ready_free(CadNativeReady *ready)
{
    if (!ready)
        return;
    g_free(ready->sink_name);
    g_free(ready->source_name);
    if (ready->sink_properties)
        pa_proplist_free(ready->sink_properties);
    if (ready->source_properties)
        pa_proplist_free(ready->source_properties);
    g_free(ready);
}

static void stop_query(ReadyState *state)
{
    if (state->operation) {
        pa_operation_cancel(state->operation);
        pa_operation_unref(state->operation);
        state->operation = NULL;
    }
}

static void free_state(gpointer data)
{
    ReadyState *state = data;
    stop_query(state);
    pa_context_unref(state->context);
    g_free(state->profile);
    g_free(state->verb);
    g_hash_table_unref(state->sink_ports);
    g_hash_table_unref(state->source_ports);
    g_free(state->sink_port);
    g_free(state->source_port);
    cad_native_ready_free(state->ready);
    g_free(state);
}

static void finish(GTask *task, GIOErrorEnum code, const char *error)
{
    g_autoptr(GTask) hold = g_object_ref(task);
    ReadyState *state = g_task_get_task_data(task);
    stop_query(state);
    g_clear_handle_id(&state->timer, g_source_remove);
    if (error)
        g_task_return_new_error(task, G_IO_ERROR, code, "%s", error);
    else
        g_task_return_pointer(task, g_steal_pointer(&state->ready),
                              (GDestroyNotify)cad_native_ready_free);
}

static void retry(GTask *task)
{
    ReadyState *state = g_task_get_task_data(task);
    stop_query(state);
    state->retry = TRUE;
}

static void query_card(GTask *task);

static void source_info(pa_context *context, const pa_source_info *info, int eol, void *data)
{
    GTask *task = data;
    ReadyState *state = g_task_get_task_data(task);
    if (eol) {
        if (eol < 0 || state->sources != 1) {
            retry(task);
            return;
        }
        state->recheck = TRUE;
        query_card(task);
        return;
    }
    if (!info || info->card != state->card || !info->name || !info->active_port ||
        !info->active_port->name || info->monitor_of_sink != PA_INVALID_INDEX ||
        info->active_port->available == PA_PORT_AVAILABLE_NO ||
        !g_hash_table_contains(state->source_ports, info->active_port->name))
        return;
    state->sources++;
    state->ready->source = info->index;
    g_free(state->ready->source_name);
    state->ready->source_name = g_strdup(info->name);
    state->ready->muted = info->mute;
    if (state->ready->source_properties)
        pa_proplist_free(state->ready->source_properties);
    state->ready->source_properties = info->proplist ? pa_proplist_copy(info->proplist) : NULL;
    g_free(state->source_port);
    state->source_port = g_strdup(info->active_port->name);
}

static void sink_info(pa_context *context, const pa_sink_info *info, int eol, void *data)
{
    GTask *task = data;
    ReadyState *state = g_task_get_task_data(task);
    if (eol) {
        if (eol < 0 || state->sinks != 1) {
            retry(task);
            return;
        }
        stop_query(state);
        state->operation = pa_context_get_source_info_list(context, source_info, task);
        if (!state->operation)
            finish(task, G_IO_ERROR_FAILED, "Could not inspect native input");
        return;
    }
    if (!info || info->card != state->card || !info->name || !info->active_port ||
        !info->active_port->name || info->active_port->available == PA_PORT_AVAILABLE_NO ||
        !g_hash_table_contains(state->sink_ports, info->active_port->name))
        return;
    state->sinks++;
    state->ready->sink = info->index;
    g_free(state->ready->sink_name);
    state->ready->sink_name = g_strdup(info->name);
    if (state->ready->sink_properties)
        pa_proplist_free(state->ready->sink_properties);
    state->ready->sink_properties = info->proplist ? pa_proplist_copy(info->proplist) : NULL;
    g_free(state->sink_port);
    state->sink_port = g_strdup(info->active_port->name);
}

static void card_info(pa_context *context, const pa_card_info *info, int eol, void *data)
{
    GTask *task = data;
    ReadyState *state = g_task_get_task_data(task);
    const char *name;
    if (eol) {
        if (eol < 0 || !state->card_valid) {
            retry(task);
            return;
        }
        if (state->recheck) {
            if (g_hash_table_contains(state->sink_ports, state->sink_port) &&
                g_hash_table_contains(state->source_ports, state->source_port))
                finish(task, 0, NULL);
            else
                retry(task);
            return;
        }
        stop_query(state);
        state->operation = pa_context_get_sink_info_list(context, sink_info, task);
        if (!state->operation)
            finish(task, G_IO_ERROR_FAILED, "Could not inspect native output");
        return;
    }
    if (!info || info->index != state->card || !info->active_profile2 ||
        !info->active_profile2->name || info->active_profile2->n_sinks != 1 ||
        info->active_profile2->n_sources != 1)
        return;
    name = info->active_profile2->name;
    if (state->verb && !state->recheck) {
        g_autofree char *prefix = g_strconcat(state->verb, " (", NULL);
        if (g_strcmp0(name, state->verb) && !g_str_has_prefix(name, prefix))
            return;
        g_free(state->profile);
        state->profile = g_strdup(name);
    } else if (g_strcmp0(name, state->profile)) {
        return;
    }
    state->card_valid = TRUE;
    for (guint i = 0; i < info->n_ports; i++) {
        const pa_card_port_info *port = info->ports[i];
        if (!port || !port->name || port->available == PA_PORT_AVAILABLE_NO)
            continue;
        for (guint j = 0; port->profiles2 && j < port->n_profiles; j++) {
            if (!port->profiles2[j] || g_strcmp0(port->profiles2[j]->name, state->profile))
                continue;
            if (port->direction & PA_DIRECTION_INPUT)
                g_hash_table_add(state->source_ports, g_strdup(port->name));
            if (port->direction & PA_DIRECTION_OUTPUT)
                g_hash_table_add(state->sink_ports, g_strdup(port->name));
        }
    }
}

static void query_card(GTask *task)
{
    ReadyState *state = g_task_get_task_data(task);
    stop_query(state);
    state->card_valid = FALSE;
    g_hash_table_remove_all(state->sink_ports);
    g_hash_table_remove_all(state->source_ports);
    state->operation =
        pa_context_get_card_info_by_index(state->context, state->card, card_info, task);
    if (!state->operation)
        finish(task, G_IO_ERROR_FAILED, "Could not inspect native profile");
}

static gboolean tick(gpointer data)
{
    GTask *task = data;
    ReadyState *state = g_task_get_task_data(task);
    GCancellable *cancel = g_task_get_cancellable(task);
    if (cancel && g_cancellable_is_cancelled(cancel)) {
        finish(task, G_IO_ERROR_CANCELLED, "Native route observation cancelled");
        return G_SOURCE_REMOVE;
    }
    if (pa_context_get_state(state->context) != PA_CONTEXT_READY) {
        finish(task, G_IO_ERROR_CONNECTION_CLOSED, "Native audio server disconnected");
        return G_SOURCE_REMOVE;
    }
    if (g_get_monotonic_time() >= state->deadline) {
        finish(task, G_IO_ERROR_TIMED_OUT, "Native profile endpoints did not become ready");
        return G_SOURCE_REMOVE;
    }
    if (state->retry) {
        state->retry = state->recheck = FALSE;
        state->sinks = state->sources = 0;
        query_card(task);
    }
    return G_SOURCE_CONTINUE;
}

static void observe_async(pa_context *context, guint32 card, const char *profile, const char *verb,
                          GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    g_autoptr(GTask) task = g_task_new(NULL, cancel, callback, data);
    ReadyState *state = g_new0(ReadyState, 1);
    state->context = pa_context_ref(context);
    state->card = card;
    state->profile = g_strdup(profile);
    state->verb = g_strdup(verb);
    state->sink_ports = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    state->source_ports = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    state->ready = g_new0(CadNativeReady, 1);
    state->deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    g_task_set_task_data(task, state, free_state);
    state->timer =
        g_timeout_add_full(G_PRIORITY_DEFAULT, 50, tick, g_object_ref(task), g_object_unref);
    query_card(task);
}

void cad_native_ready_async(pa_context *context, guint32 card, const char *profile,
                            GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    observe_async(context, card, profile, NULL, cancel, callback, data);
}

void cad_native_ready_mode_async(pa_context *context, guint32 card, const char *verb,
                                 GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    observe_async(context, card, NULL, verb, cancel, callback, data);
}

CadNativeReady *cad_native_ready_finish(GAsyncResult *result, GError **error)
{
    g_return_val_if_fail(G_IS_TASK(result), NULL);
    return g_task_propagate_pointer(G_TASK(result), error);
}
