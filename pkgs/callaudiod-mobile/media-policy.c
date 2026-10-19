/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "media-policy.h"

#define INITIAL_CALL_VOLUME (PA_VOLUME_NORM / 4)

typedef struct {
    char *sink, *source, *card_name, *card_serial;
    guint32 card;
    pa_cvolume volume;
    gboolean speaker;
} Device;

typedef enum { OBSERVE, RING, ROUTE, RESTORE } Request;
typedef struct {
    pa_operation *operation;
    Request request;
    Device device;
    guint32 sink, source;
    guint64 epoch, query;
    gint64 deadline;
    guint timer, step;
    gboolean finished;
} Transaction;

struct _CadMediaPolicy {
    GObject parent;
    pa_context *context;
    GSettings *settings;
    Device current, saved;
    guint64 epoch, query;
    gboolean in_call, writing, routed;
    pa_volume_t call_volume;
};

G_DEFINE_TYPE(CadMediaPolicy, cad_media_policy, G_TYPE_OBJECT)
static guint changed_signal;
static void write_next(GTask *task);
static void quiet_media(CadMediaPolicy *self);

static void device_clear(Device *device)
{
    g_free(device->sink);
    g_free(device->source);
    g_free(device->card_name);
    g_free(device->card_serial);
    *device = (Device){.card = PA_INVALID_INDEX};
}

static void device_copy(Device *to, const Device *from)
{
    device_clear(to);
    *to = *from;
    to->sink = g_strdup(from->sink);
    to->source = g_strdup(from->source);
    to->card_name = g_strdup(from->card_name);
    to->card_serial = g_strdup(from->card_serial);
}

static void stop_operation(Transaction *state)
{
    if (state->operation) {
        pa_operation_cancel(state->operation);
        pa_operation_unref(state->operation);
        state->operation = NULL;
    }
}

static void free_transaction(gpointer data)
{
    Transaction *state = data;
    stop_operation(state);
    device_clear(&state->device);
    g_free(state);
}

static void finish(GTask *task, gboolean success)
{
    g_autoptr(GTask) hold = g_object_ref(task);
    CadMediaPolicy *self = g_task_get_source_object(task);
    Transaction *state = g_task_get_task_data(task);
    if (state->finished)
        return;
    state->finished = TRUE;
    stop_operation(state);
    g_clear_handle_id(&state->timer, g_source_remove);
    if (state->epoch == self->epoch && state->request != OBSERVE)
        self->writing = FALSE;
    g_task_return_boolean(task, success);
}

static gboolean current(GTask *task)
{
    CadMediaPolicy *self = g_task_get_source_object(task);
    Transaction *state = g_task_get_task_data(task);
    if (state->finished)
        return FALSE;
    if (state->epoch != self->epoch || (state->request == OBSERVE && state->query != self->query) ||
        pa_context_get_state(self->context) != PA_CONTEXT_READY ||
        g_get_monotonic_time() >= state->deadline) {
        finish(task, FALSE);
        return FALSE;
    }
    return TRUE;
}

static gboolean tick(gpointer data) { return current(data) ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE; }

static GTask *transaction(CadMediaPolicy *self, Request request, GAsyncReadyCallback callback,
                          gpointer data)
{
    GTask *task = g_task_new(self, NULL, callback, data);
    Transaction *state = g_new0(Transaction, 1);
    state->request = request;
    state->device.card = PA_INVALID_INDEX;
    state->epoch = self->epoch;
    state->query = self->query;
    state->deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    g_task_set_task_data(task, state, free_transaction);
    state->timer =
        g_timeout_add_full(G_PRIORITY_DEFAULT, 50, tick, g_object_ref(task), g_object_unref);
    return task;
}

static void selected(pa_context *context, int success, void *data)
{
    GTask *task = data;
    Transaction *state = g_task_get_task_data(task);
    if (!current(task))
        return;
    stop_operation(state);
    if (!success)
        finish(task, FALSE);
    else
        write_next(task);
}

static void write_next(GTask *task)
{
    CadMediaPolicy *self = g_task_get_source_object(task);
    Transaction *state = g_task_get_task_data(task);
    pa_cvolume volume = state->device.volume;
    if (!current(task))
        return;
    stop_operation(state);
    switch (state->step++) {
    case 0:
        if (state->request == ROUTE)
            pa_cvolume_set(&volume, volume.channels, self->call_volume);
        else if (state->request == RING)
            pa_cvolume_set(&volume, volume.channels, INITIAL_CALL_VOLUME);
        state->operation = pa_context_set_sink_volume_by_index(self->context, state->sink, &volume,
                                                               selected, task);
        break;
    case 1:
        if (state->request == RING) {
            finish(task, TRUE);
            return;
        }
        state->operation =
            pa_context_set_default_sink(self->context, state->device.sink, selected, task);
        break;
    case 2:
        if (state->device.source) {
            state->operation =
                pa_context_set_default_source(self->context, state->device.source, selected, task);
            break;
        }
        G_GNUC_FALLTHROUGH;
    default:
        device_copy(&self->current, &state->device);
        if (state->request == ROUTE)
            pa_cvolume_set(&self->current.volume, self->current.volume.channels, self->call_volume);
        finish(task, TRUE);
        cad_media_policy_refresh(self);
        return;
    }
    if (!state->operation)
        finish(task, FALSE);
}

static void source_info(pa_context *context, const pa_source_info *info, int eol, void *data)
{
    GTask *task = data;
    Transaction *state = g_task_get_task_data(task);
    if (!current(task))
        return;
    if (!info || eol) {
        finish(task, FALSE);
        return;
    }
    if (info->card != state->device.card || info->monitor_of_sink != PA_INVALID_INDEX) {
        finish(task, FALSE);
        return;
    }
    state->device.source = g_strdup(info->name);
    write_next(task);
}

static void card_info(pa_context *context, const pa_card_info *info, int eol, void *data)
{
    GTask *task = data;
    CadMediaPolicy *self = g_task_get_source_object(task);
    Transaction *state = g_task_get_task_data(task);
    if (!current(task))
        return;
    if (!info || eol || info->index != state->device.card) {
        finish(task, FALSE);
        return;
    }
    stop_operation(state);
    state->device.card_name = g_strdup(info->name);
    state->device.card_serial = g_strdup(pa_proplist_gets(info->proplist, "object.serial"));
    if (state->request == OBSERVE) {
        gboolean changed = self->current.card != state->device.card ||
                           self->current.speaker != state->device.speaker;
        gboolean first_call_snapshot = self->in_call && !self->routed && !self->saved.sink;
        if (self->in_call && self->routed && !self->writing &&
            !g_strcmp0(self->current.sink, state->device.sink)) {
            pa_volume_t volume = pa_cvolume_max(&state->device.volume);
            if (self->call_volume != volume) {
                self->call_volume = volume;
                if (self->settings)
                    g_settings_set_uint(self->settings, "call-volume", volume);
            }
        }
        device_copy(&self->current, &state->device);
        if (first_call_snapshot)
            device_copy(&self->saved, &state->device);
        finish(task, TRUE);
        if (first_call_snapshot)
            quiet_media(self);
        if (changed)
            g_signal_emit(self, changed_signal, 0);
    } else if (state->request == RESTORE) {
        if (g_strcmp0(self->saved.card_name, state->device.card_name) ||
            g_strcmp0(self->saved.card_serial, state->device.card_serial)) {
            finish(task, FALSE); /* A reused card index is not the previous device. */
            return;
        }
        state->device.volume = self->saved.volume;
        state->device.source = g_strdup(self->saved.source);
        write_next(task);
    } else if (state->request == RING) {
        if (g_strcmp0(self->saved.card_name, state->device.card_name) ||
            g_strcmp0(self->saved.card_serial, state->device.card_serial)) {
            finish(task, FALSE);
            return;
        }
        write_next(task);
    } else {
        state->operation =
            pa_context_get_source_info_by_index(self->context, state->source, source_info, task);
        if (!state->operation)
            finish(task, FALSE);
    }
}

static void sink_info(pa_context *context, const pa_sink_info *info, int eol, void *data)
{
    GTask *task = data;
    CadMediaPolicy *self = g_task_get_source_object(task);
    Transaction *state = g_task_get_task_data(task);
    if (!current(task))
        return;
    if (!info || eol || info->card == PA_INVALID_INDEX) {
        finish(task, FALSE);
        return;
    }
    stop_operation(state);
    state->sink = info->index;
    state->device.sink = g_strdup(info->name);
    state->device.card = info->card;
    state->device.volume = info->volume;
    state->device.speaker =
        info->active_port && info->active_port->type == PA_DEVICE_PORT_TYPE_SPEAKER;
    state->operation =
        pa_context_get_card_info_by_index(self->context, info->card, card_info, task);
    if (!state->operation)
        finish(task, FALSE);
}

static void server_info(pa_context *context, const pa_server_info *info, void *data)
{
    GTask *task = data;
    CadMediaPolicy *self = g_task_get_source_object(task);
    Transaction *state = g_task_get_task_data(task);
    if (!current(task))
        return;
    stop_operation(state);
    if (!info || !info->default_sink_name) {
        finish(task, FALSE);
        return;
    }
    state->device.source = g_strdup(info->default_source_name);
    state->operation =
        pa_context_get_sink_info_by_name(self->context, info->default_sink_name, sink_info, task);
    if (!state->operation)
        finish(task, FALSE);
}

void cad_media_policy_refresh(CadMediaPolicy *self)
{
    g_autoptr(GTask) task = NULL;
    Transaction *state;
    if (!self || self->writing)
        return;
    ++self->query;
    task = transaction(self, OBSERVE, NULL, NULL);
    state = g_task_get_task_data(task);
    state->operation = pa_context_get_server_info(self->context, server_info, task);
    if (!state->operation)
        finish(task, FALSE);
}

static void quiet_media(CadMediaPolicy *self)
{
    /* Quiet the selected media endpoint for the incoming ringtone too. The
     * duplex endpoint is independently limited before modem PCM preparation.
     */
    if (self->saved.sink) {
        g_autoptr(GTask) task = transaction(self, RING, NULL, NULL);
        Transaction *state = g_task_get_task_data(task);
        self->writing = TRUE;
        state->operation =
            pa_context_get_sink_info_by_name(self->context, self->saved.sink, sink_info, task);
        if (!state->operation)
            finish(task, FALSE);
    }
}

void cad_media_policy_begin(CadMediaPolicy *self)
{
    if (!self || self->in_call)
        return;
    ++self->epoch;
    self->in_call = TRUE;
    self->routed = FALSE;
    if (self->settings)
        self->call_volume = g_settings_get_uint(self->settings, "call-volume");
    device_copy(&self->saved, &self->current);
    if (self->saved.sink)
        quiet_media(self);
    else
        cad_media_policy_refresh(self);
}

void cad_media_policy_end_async(CadMediaPolicy *self, GAsyncReadyCallback callback, gpointer data)
{
    g_autoptr(GTask) task = NULL;
    Transaction *state;
    if (!self->in_call) {
        task = g_task_new(self, NULL, callback, data);
        g_task_return_boolean(task, TRUE);
        return;
    }
    ++self->epoch;
    task = transaction(self, RESTORE, callback, data);
    state = g_task_get_task_data(task);
    self->in_call = FALSE;
    self->writing = FALSE;
    self->routed = FALSE;
    if (!self->saved.sink) {
        finish(task, TRUE);
        return;
    }
    self->writing = TRUE;
    state->operation =
        pa_context_get_sink_info_by_name(self->context, self->saved.sink, sink_info, task);
    if (!state->operation)
        finish(task, FALSE);
}

void cad_media_policy_route_async(CadMediaPolicy *self, guint32 sink, guint32 source,
                                  GAsyncReadyCallback callback, gpointer data)
{
    g_autoptr(GTask) task = NULL;
    Transaction *state;
    ++self->epoch;
    task = transaction(self, ROUTE, callback, data);
    state = g_task_get_task_data(task);
    state->source = source;
    self->routed = TRUE;
    self->writing = TRUE;
    state->operation = pa_context_get_sink_info_by_index(self->context, sink, sink_info, task);
    if (!state->operation)
        finish(task, FALSE);
}

gboolean cad_media_policy_route_finish(CadMediaPolicy *self, GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}

guint32 cad_media_policy_get_card(CadMediaPolicy *self)
{
    return !self                            ? PA_INVALID_INDEX
           : self->in_call && !self->routed ? self->saved.card
                                            : self->current.card;
}

gboolean cad_media_policy_get_speaker(CadMediaPolicy *self)
{
    return self && (self->in_call && !self->routed ? self->saved.speaker : self->current.speaker);
}

static void finalize(GObject *object)
{
    CadMediaPolicy *self = CAD_MEDIA_POLICY(object);
    device_clear(&self->current);
    device_clear(&self->saved);
    if (self->settings)
        g_settings_sync();
    g_clear_object(&self->settings);
    pa_context_unref(self->context);
    G_OBJECT_CLASS(cad_media_policy_parent_class)->finalize(object);
}

static void cad_media_policy_class_init(CadMediaPolicyClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = finalize;
    changed_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                  NULL, NULL, G_TYPE_NONE, 0);
}

static void cad_media_policy_init(CadMediaPolicy *self)
{
    GSettingsSchemaSource *source = g_settings_schema_source_get_default();
    g_autoptr(GSettingsSchema) schema = NULL;

    self->current.card = self->saved.card = PA_INVALID_INDEX;
    self->call_volume = INITIAL_CALL_VOLUME;
    if (source)
        schema = g_settings_schema_source_lookup(source, "org.mobian-project.CallAudio", TRUE);
    if (schema)
        self->settings = g_settings_new_full(schema, NULL, NULL);
}

CadMediaPolicy *cad_media_policy_new(pa_context *context)
{
    CadMediaPolicy *self = g_object_new(CAD_TYPE_MEDIA_POLICY, NULL);
    self->context = pa_context_ref(context);
    cad_media_policy_refresh(self);
    return self;
}
