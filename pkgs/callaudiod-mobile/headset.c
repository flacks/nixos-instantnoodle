/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "headset.h"

typedef enum { LIST, PREPARE, RESTORE, MUTE_SOURCE } Request;
typedef enum {
    ORIGINAL,
    APPLY_PENDING,
    APPLY_ACKED,
    APPLIED,
    RESTORE_PENDING,
    RESTORE_ACKED,
    UNCERTAIN,
} ProfilePhase;
struct _CadHeadsetLease {
    guint refs;
    pa_context *context;
    CadHeadset *headset;
    gboolean busy;
    ProfilePhase profile_phase;
};
typedef struct {
    pa_context *context;
    pa_operation *operation;
    Request request;
    CadHeadset *headset;
    CadHeadsetLease *lease;
    GPtrArray *cards;
    CadNativeReady *endpoints;
    GCancellable *observation;
    guint32 source;
    char *source_serial;
    gboolean muted;
    guint timer;
    gint64 deadline;
    gboolean seen, recheck, retry, finished, owns_lease;
} HeadsetTask;

CadHeadsetLease *cad_headset_lease_new(pa_context *context, const CadHeadset *headset)
{
    CadHeadsetLease *lease = g_new0(CadHeadsetLease, 1);
    lease->refs = 1;
    lease->context = pa_context_ref(context);
    lease->headset = cad_headset_copy(headset);
    return lease;
}
CadHeadsetLease *cad_headset_lease_ref(CadHeadsetLease *lease)
{
    lease->refs++;
    return lease;
}
void cad_headset_lease_unref(CadHeadsetLease *lease)
{
    if (!lease || --lease->refs)
        return;
    pa_context_unref(lease->context);
    cad_headset_free(lease->headset);
    g_free(lease);
}

gboolean cad_headset_lease_has_pending_profile(CadHeadsetLease *lease)
{
    return lease->profile_phase != ORIGINAL && lease->profile_phase != APPLIED;
}

void cad_headset_free(CadHeadset *headset)
{
    if (!headset)
        return;
    g_free(headset->name);
    g_free(headset->serial);
    g_free(headset->label);
    g_free(headset->profile);
    g_free(headset->previous_profile);
    g_free(headset);
}

CadHeadset *cad_headset_copy(const CadHeadset *headset)
{
    CadHeadset *copy = g_new0(CadHeadset, 1);
    copy->card = headset->card;
    copy->name = g_strdup(headset->name);
    copy->serial = g_strdup(headset->serial);
    copy->label = g_strdup(headset->label);
    copy->profile = g_strdup(headset->profile);
    copy->previous_profile = g_strdup(headset->previous_profile);
    return copy;
}

static const char *property(pa_proplist *properties, const char *key)
{
    return properties ? pa_proplist_gets(properties, key) : NULL;
}

static gboolean serial_valid(const char *value)
{
    guint64 serial;
    return value && g_ascii_string_to_unsigned(value, 10, 1, G_MAXUINT64, &serial, NULL);
}

static const pa_card_profile_info2 *preferred_profile(const pa_card_info *card)
{
    const pa_card_profile_info2 *best = NULL;
    guint i;
    if (g_strcmp0(property(card->proplist, "device.api"), "bluez5"))
        return NULL;
    for (i = 0; card->profiles2 && i < card->n_profiles; i++) {
        const pa_card_profile_info2 *profile = card->profiles2[i];
        if (!profile || !profile->name || !profile->available || profile->n_sinks != 1 ||
            profile->n_sources != 1)
            continue;
        if (!best || profile->priority > best->priority ||
            (profile->priority == best->priority && strcmp(profile->name, best->name) > 0))
            best = profile;
    }
    return best;
}

static CadHeadset *snapshot(const pa_card_info *card)
{
    const pa_card_profile_info2 *profile = preferred_profile(card);
    const char *serial = property(card->proplist, "object.serial");
    const char *label = property(card->proplist, PA_PROP_DEVICE_DESCRIPTION);
    CadHeadset *headset;
    if (!profile || !card->name || !serial_valid(serial) || !card->active_profile2 ||
        !card->active_profile2->name || card->index == PA_INVALID_INDEX)
        return NULL;
    headset = g_new0(CadHeadset, 1);
    headset->card = card->index;
    headset->name = g_strdup(card->name);
    headset->serial = g_strdup(serial);
    headset->label =
        g_strdup(label && g_utf8_validate(label, -1, NULL) ? label : "Bluetooth headset");
    headset->profile = g_strdup(profile->name);
    headset->previous_profile = g_strdup(card->active_profile2->name);
    return headset;
}

static void stop_operation(HeadsetTask *state)
{
    if (state->operation) {
        pa_operation_cancel(state->operation);
        pa_operation_unref(state->operation);
        state->operation = NULL;
    }
}

static void free_state(gpointer data)
{
    HeadsetTask *state = data;
    stop_operation(state);
    pa_context_unref(state->context);
    cad_headset_lease_unref(state->lease);
    g_clear_pointer(&state->cards, g_ptr_array_unref);
    cad_native_ready_free(state->endpoints);
    g_clear_object(&state->observation);
    g_free(state->source_serial);
    g_free(state);
}

static void finish(GTask *task, GIOErrorEnum code, const char *message)
{
    g_autoptr(GTask) hold = g_object_ref(task);
    HeadsetTask *state = g_task_get_task_data(task);
    if (state->finished)
        return;
    state->finished = TRUE;
    if (state->owns_lease) {
        if (state->lease->profile_phase == APPLY_PENDING ||
            state->lease->profile_phase == RESTORE_PENDING)
            state->lease->profile_phase = UNCERTAIN;
        state->lease->busy = FALSE;
    }
    stop_operation(state);
    if (state->observation)
        g_cancellable_cancel(state->observation);
    g_clear_handle_id(&state->timer, g_source_remove);
    if (message)
        g_task_return_new_error(task, G_IO_ERROR, code, "%s", message);
    else if (state->request == LIST)
        g_task_return_pointer(task, g_steal_pointer(&state->cards),
                              (GDestroyNotify)g_ptr_array_unref);
    else if (state->request == PREPARE)
        g_task_return_pointer(task, g_steal_pointer(&state->endpoints),
                              (GDestroyNotify)cad_native_ready_free);
    else
        g_task_return_boolean(task, TRUE);
}

static gboolean cancelled(GTask *task)
{
    HeadsetTask *state = g_task_get_task_data(task);
    GCancellable *cancel = g_task_get_cancellable(task);
    if (state->finished)
        return TRUE;
    if (cancel && g_cancellable_is_cancelled(cancel))
        finish(task, G_IO_ERROR_CANCELLED, "Headset request cancelled");
    else if (pa_context_get_state(state->context) != PA_CONTEXT_READY)
        finish(task, G_IO_ERROR_CONNECTION_CLOSED, "Headset audio server disconnected");
    else if (g_get_monotonic_time() >= state->deadline)
        finish(task, G_IO_ERROR_TIMED_OUT, "Headset request timed out");
    return state->finished;
}

static void query_card(GTask *task);

static gboolean tick(gpointer data)
{
    GTask *task = data;
    HeadsetTask *state = g_task_get_task_data(task);
    if (cancelled(task))
        return G_SOURCE_REMOVE;
    if (state->retry)
        query_card(task);
    return state->finished ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}

static gboolean endpoints_valid(const CadNativeReady *ready)
{
    const char *source_device = property(ready->source_properties, "device.id");
    const char *sink_device = property(ready->sink_properties, "device.id");
    const char *source_api = property(ready->source_properties, "device.api");
    /* WirePlumber's input loopback can omit device.api; the output must
     * identify BlueZ, and both directions must identify the same device. */
    return serial_valid(property(ready->source_properties, "object.serial")) &&
           serial_valid(property(ready->sink_properties, "object.serial")) && source_device &&
           *source_device && !g_strcmp0(source_device, sink_device) &&
           !g_strcmp0(property(ready->sink_properties, "device.api"), "bluez5") &&
           (!source_api || !g_strcmp0(source_api, "bluez5"));
}

static void observed(GObject *object, GAsyncResult *result, gpointer data)
{
    g_autoptr(GTask) task = data;
    HeadsetTask *state = g_task_get_task_data(task);
    CadNativeReady *ready = cad_native_ready_finish(result, NULL);
    if (cancelled(task)) {
        cad_native_ready_free(ready);
        return;
    }
    if (!ready || !endpoints_valid(ready)) {
        cad_native_ready_free(ready);
        finish(task, G_IO_ERROR_FAILED, "Headset endpoints did not become ready");
        return;
    }
    state->endpoints = ready;
    state->recheck = TRUE;
    query_card(task);
}

static void selected(pa_context *context, int success, void *data)
{
    GTask *task = data;
    HeadsetTask *state = g_task_get_task_data(task);
    if (cancelled(task))
        return;
    if (!success) {
        /* The card or requested profile may have vanished since card_info.
         * Keep the failed write uncertain even when falling back to the phone. */
        if (pa_context_errno(context) == PA_ERR_NOENTITY)
            finish(task, G_IO_ERROR_NOT_FOUND, "Headset profile unavailable");
        else
            finish(task, G_IO_ERROR_FAILED, "Headset profile selection failed");
        return;
    }
    stop_operation(state);
    if (state->lease->profile_phase == APPLY_PENDING)
        state->lease->profile_phase = APPLY_ACKED;
    else if (state->lease->profile_phase == RESTORE_PENDING)
        state->lease->profile_phase = RESTORE_ACKED;
    if (state->request == RESTORE) {
        state->recheck = TRUE;
        query_card(task);
    } else {
        state->observation = g_cancellable_new();
        cad_native_ready_async(context, state->headset->card, state->headset->profile,
                               state->observation, observed, g_object_ref(task));
    }
}

static void card_info(pa_context *context, const pa_card_info *card, int eol, void *data)
{
    GTask *task = data;
    HeadsetTask *state = g_task_get_task_data(task);
    CadHeadset *wanted = state->headset;
    if (cancelled(task))
        return;
    if (eol) {
        if (eol < 0 && pa_context_errno(context) != PA_ERR_NOENTITY) {
            finish(task, G_IO_ERROR_FAILED, "Could not inspect headset card");
        } else if (eol < 0 || (state->request != LIST && !state->seen)) {
            finish(task, G_IO_ERROR_NOT_FOUND, "Headset card unavailable");
        } else if (state->retry) {
            stop_operation(state);
        } else if (state->request == LIST || state->recheck) {
            finish(task, 0, NULL);
        } else {
            ProfilePhase before = state->lease->profile_phase;
            stop_operation(state);
            if (state->request == PREPARE &&
                !g_strcmp0(wanted->profile, wanted->previous_profile)) {
                selected(context, 1, task);
                return;
            }
            /* Cancelling this operation does not retract the server-side
             * command. Only its own successful ACK settles the write. */
            state->lease->profile_phase =
                state->request == PREPARE ? APPLY_PENDING : RESTORE_PENDING;
            state->operation = pa_context_set_card_profile_by_index(
                context, wanted->card,
                state->request == RESTORE ? wanted->previous_profile : wanted->profile, selected,
                task);
            if (!state->operation) {
                state->lease->profile_phase = before; /* Nothing was submitted. */
                finish(task, G_IO_ERROR_FAILED, "Could not select headset profile");
            }
        }
        return;
    }
    if (!card)
        return;
    if (state->request == LIST) {
        CadHeadset *headset = snapshot(card);
        if (headset)
            g_ptr_array_add(state->cards, headset);
        return;
    }
    if (state->seen || card->index != wanted->card || g_strcmp0(card->name, wanted->name) ||
        g_strcmp0(property(card->proplist, "object.serial"), wanted->serial) ||
        g_strcmp0(property(card->proplist, "device.api"), "bluez5") || !card->active_profile2 ||
        !card->active_profile2->name) {
        finish(task, G_IO_ERROR_NOT_FOUND, "Headset identity changed");
        return;
    }
    state->seen = TRUE;
    if (state->request == PREPARE) {
        const pa_card_profile_info2 *best = preferred_profile(card);
        const char *expected = state->recheck ? wanted->profile : wanted->previous_profile;
        if (!best || g_strcmp0(best->name, wanted->profile) ||
            g_strcmp0(card->active_profile2->name, expected))
            finish(task, G_IO_ERROR_BUSY, "Headset profile changed; refresh selection");
        else if (state->recheck && state->lease->profile_phase == APPLY_ACKED)
            state->lease->profile_phase = APPLIED;
    } else if (!g_strcmp0(card->active_profile2->name, wanted->previous_profile)) {
        if (state->lease->profile_phase == APPLY_ACKED) {
            /* Cancellation after ACK can precede profile publication. Seeing
             * the old profile cannot prove the acknowledged change applied. */
            state->retry = TRUE;
        } else {
            state->lease->profile_phase = ORIGINAL;
            state->recheck = TRUE;
        }
    } else if (g_strcmp0(card->active_profile2->name, wanted->profile)) {
        finish(task, G_IO_ERROR_BUSY, "Preserving a newer headset profile selection");
    } else if (state->lease->profile_phase == ORIGINAL) {
        finish(task, G_IO_ERROR_BUSY, "This lease did not select the headset profile");
    } else if (state->lease->profile_phase == RESTORE_ACKED) {
        /* The server acknowledged restoration but its active-profile
         * publication may lag. Do not issue another profile write. */
        state->retry = TRUE;
    } else if (state->lease->profile_phase == APPLY_ACKED) {
        state->lease->profile_phase = APPLIED;
    }
}

static void query_card(GTask *task)
{
    HeadsetTask *state = g_task_get_task_data(task);
    stop_operation(state);
    state->seen = FALSE;
    state->retry = FALSE;
    state->operation =
        pa_context_get_card_info_by_index(state->context, state->headset->card, card_info, task);
    if (!state->operation)
        finish(task, G_IO_ERROR_FAILED, "Could not inspect headset card");
}

static void muted_source(pa_context *context, int success, void *data)
{
    GTask *task = data;
    if (cancelled(task))
        return;
    if (!success && pa_context_errno(context) == PA_ERR_NOENTITY)
        finish(task, G_IO_ERROR_NOT_FOUND, "Headset source disappeared during mute");
    else
        finish(task, G_IO_ERROR_FAILED, success ? NULL : "Headset source mute failed");
}

static void mute_source_info(pa_context *context, const pa_source_info *source, int eol, void *data)
{
    GTask *task = data;
    HeadsetTask *state = g_task_get_task_data(task);
    if (cancelled(task))
        return;
    if (eol) {
        if (eol < 0 && pa_context_errno(context) != PA_ERR_NOENTITY) {
            finish(task, G_IO_ERROR_FAILED, "Could not inspect headset source");
            return;
        }
        if (eol < 0 || !state->seen) {
            finish(task, G_IO_ERROR_NOT_FOUND, "Headset source disappeared");
            return;
        }
        stop_operation(state);
        state->operation = pa_context_set_source_mute_by_index(context, state->source, state->muted,
                                                               muted_source, task);
        if (!state->operation)
            finish(task, G_IO_ERROR_FAILED, "Could not set headset source mute");
    } else if (!source || state->seen || source->index != state->source ||
               source->card != state->headset->card ||
               g_strcmp0(property(source->proplist, "object.serial"), state->source_serial)) {
        finish(task, G_IO_ERROR_NOT_FOUND, "Headset source identity changed");
    } else {
        state->seen = TRUE;
    }
}

static void request_async(pa_context *context, Request request, CadHeadsetLease *lease,
                          const CadNativeReady *ready, gboolean muted, GCancellable *cancel,
                          GAsyncReadyCallback callback, gpointer data)
{
    g_autoptr(GTask) task = g_task_new(NULL, cancel, callback, data);
    HeadsetTask *state = g_new0(HeadsetTask, 1);
    state->context = pa_context_ref(context);
    state->request = request;
    state->cards = g_ptr_array_new_with_free_func((GDestroyNotify)cad_headset_free);
    state->lease = lease ? cad_headset_lease_ref(lease) : NULL;
    state->headset = lease ? lease->headset : NULL;
    state->muted = muted;
    if (ready) {
        state->source = ready->source;
        state->source_serial = g_strdup(property(ready->source_properties, "object.serial"));
    }
    state->deadline = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
    g_task_set_task_data(task, state, free_state);
    state->timer =
        g_timeout_add_full(G_PRIORITY_DEFAULT, 50, tick, g_object_ref(task), g_object_unref);
    if (cancelled(task))
        return;
    if (lease) {
        if (lease->busy || lease->profile_phase == UNCERTAIN ||
            (request == PREPARE && lease->profile_phase != ORIGINAL)) {
            finish(task, G_IO_ERROR_BUSY, "Headset profile command is pending or uncertain");
            return;
        }
        lease->busy = state->owns_lease = TRUE;
    }
    if (request == MUTE_SOURCE) {
        if (!ready || !serial_valid(state->source_serial) || state->source == PA_INVALID_INDEX) {
            finish(task, G_IO_ERROR_INVALID_ARGUMENT, "No prepared headset source");
            return;
        }
        state->operation =
            pa_context_get_source_info_by_index(context, state->source, mute_source_info, task);
        if (!state->operation)
            finish(task, G_IO_ERROR_FAILED, "Could not inspect headset source");
    } else if (request == LIST) {
        state->operation = pa_context_get_card_info_list(context, card_info, task);
        if (!state->operation)
            finish(task, G_IO_ERROR_FAILED, "Could not discover headset cards");
    } else {
        query_card(task);
    }
}

void cad_headset_list_async(pa_context *context, GCancellable *cancel, GAsyncReadyCallback callback,
                            gpointer data)
{
    request_async(context, LIST, NULL, NULL, FALSE, cancel, callback, data);
}
GPtrArray *cad_headset_list_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}
void cad_headset_prepare_async(CadHeadsetLease *lease, GCancellable *cancel,
                               GAsyncReadyCallback callback, gpointer data)
{
    request_async(lease->context, PREPARE, lease, NULL, FALSE, cancel, callback, data);
}
CadNativeReady *cad_headset_prepare_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}
void cad_headset_restore_async(CadHeadsetLease *lease, GCancellable *cancel,
                               GAsyncReadyCallback callback, gpointer data)
{
    request_async(lease->context, RESTORE, lease, NULL, FALSE, cancel, callback, data);
}
gboolean cad_headset_restore_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}

void cad_headset_mute_async(CadHeadsetLease *lease, const CadNativeReady *ready, gboolean muted,
                            GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    request_async(lease->context, MUTE_SOURCE, lease, ready, muted, cancel, callback, data);
}

gboolean cad_headset_mute_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}
