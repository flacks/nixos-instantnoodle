/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "route-owner.h"
#include "cad-pulse.h"
#include "headset.h"
#include "route-client.h"

#define RECOVERY_CONNECT_ATTEMPTS 30

typedef enum {
    IDLE,
    CONFIRMING,
    BINDING,
    RECOVERING,
    ACTIVE,
    RELEASING,
    AUDIO_WAIT,
    MEDIA,
    FAILED
} Phase;
typedef enum {
    CONFIRM,
    BIND,
    REBIND,
    QUIESCE,
    RESTORE,
    PROFILE,
    SOURCE_MUTE,
    HEADSET_READY,
    HEADSET_PCM,
    HEADSET_HOLD,
    HEADSET_RESTORE,
    MUTE,
    RELEASE,
    CALL_MODE,
    DEFAULT_MODE,
    HEADSET_OUTPUT,
    NATIVE_OUTPUT,
    INITIAL_OUTPUT,
    MEDIA_OUTPUT
} Step;

struct _CadRouteOwner {
    GObject parent;
    CadCallWatch *watch;
    CadRouteClient *client;
    char *socket_path, *call, *modem_owner;
    char *intent_call, *intent_owner;
    guint server_uid, idle, recovery_retry, recovery_attempts;
    guint32 initial_source;
    guint64 epoch, rejected_epoch;
    guint64 call_serial, intent_serial;
    CadRouteController control;
    CadRouteAction action;
    CadRoute initial_route, wanted_route, recovery_route;
    gboolean initial_muted, wanted_muted, intent_muted;
    gboolean ending, drained, busy, confirmed, bound, resume_native, recovered, audio_lost;
    gboolean recovery_mode_attempted;
    Phase phase;
    GQueue waiters;
    GQueue selections;
    GPtrArray *headsets;
    GHashTable *blocked_headsets;
    pa_context *headset_context;
    GCancellable *scan_cancel;
    gboolean scan_again;
    CadHeadset *wanted_headset, *active_headset;
    CadHeadsetLease *headset_lease;
    CadNativeReady *headset_ready;
    CadMediaPolicy *media;
    guint32 output_sink, output_source;
    guint32 media_card;
    gboolean media_speaker, follow_media;
    gboolean media_ready;
};

typedef struct {
    CadRouteOwner *self;
    Step step;
    gboolean success;
} Completion;
typedef struct {
    CadRouteOwner *self;
    CadRouteObservation value;
    guint32 source;
} Observation;

G_DEFINE_TYPE(CadRouteOwner, cad_route_owner, G_TYPE_OBJECT)
static guint changed_signal;
static void schedule(CadRouteOwner *self);
static void root(CadRouteOwner *self, Step step, const char *operation, GVariant *parameters);
static void native(CadRouteOwner *self, Step step, CadOperationType type, guint value);
static void headset_restore(CadRouteOwner *self);
static void headset_prepare(CadRouteOwner *self);
static void headset_mute(CadRouteOwner *self);
static void output(CadRouteOwner *self, Step step);
static void media_changed(CadMediaPolicy *policy, CadRouteOwner *self);
static void follow_media_route(CadRouteOwner *self);
static void attach_media(CadRouteOwner *self);
static Completion *completion_new(CadRouteOwner *self, Step step);
static void output_done(GObject *object, GAsyncResult *result, gpointer data);

static char *headset_key(const CadHeadset *headset)
{
    /* Serial alone can be reused for a different card after server restart.
     * Reconnection alone does not prove an outstanding profile write drained. */
    return g_strdup_printf("%zu:%s:%s", strlen(headset->name), headset->name, headset->serial);
}

static gboolean same_headset(const CadHeadset *a, const CadHeadset *b)
{
    return a && b && a->card == b->card && !g_strcmp0(a->serial, b->serial) &&
           !g_strcmp0(a->name, b->name);
}

static gboolean headset_blocked(CadRouteOwner *self, const CadHeadset *headset)
{
    g_autofree char *key = headset_key(headset);
    return g_hash_table_contains(self->blocked_headsets, key);
}

static void publish(CadRouteOwner *self) { g_signal_emit(self, changed_signal, 0); }

static void reply(CadOperation *op, gboolean success)
{
    op->success = success;
    if (op->callback)
        op->callback(op);
    g_free(op);
}

static void finish_waiters(CadRouteOwner *self, gboolean success)
{
    g_autofree char *route = cad_route_owner_get_route_id(self);
    while (!g_queue_is_empty(&self->selections)) {
        GTask *task = g_queue_pop_head(&self->selections);
        g_task_return_boolean(task, success && !g_strcmp0(route, g_task_get_task_data(task)));
        g_object_unref(task);
    }
    while (!g_queue_is_empty(&self->waiters)) {
        CadOperation *op = g_queue_pop_head(&self->waiters);
        guint value = GPOINTER_TO_UINT(op->value);
        gboolean matches = FALSE;
        switch (op->type) {
        case CAD_OPERATION_ENABLE_SPEAKER:
            matches = self->phase == ACTIVE && value == (self->control.route == CAD_ROUTE_SPEAKER);
            break;
        case CAD_OPERATION_MUTE_MIC:
            matches = self->phase == ACTIVE &&
                      value == (self->control.muted ? CALL_AUDIO_MIC_OFF : CALL_AUDIO_MIC_ON);
            break;
        case CAD_OPERATION_SELECT_MODE:
            matches =
                value == (self->phase == IDLE ? CALL_AUDIO_MODE_DEFAULT : CALL_AUDIO_MODE_CALL);
            break;
        default:
            break;
        }
        reply(op, success && matches);
    }
}

static gboolean identity_lost(CadRouteOwner *self)
{
    /* Observation epochs also change while an unrelated waiting call's state
     * loads. Only a confirmed identity/state loss ends an established lease.
     */
    return g_strcmp0(self->modem_owner, cad_call_watch_get_owner(self->watch)) != 0 ||
           self->call_serial != cad_call_watch_get_call_serial(self->watch, self->call) ||
           (cad_call_watch_is_ready(self->watch) &&
            g_strcmp0(self->call, cad_call_watch_get_path(self->watch)) != 0);
}

static void refresh_mute_intent(CadRouteOwner *self)
{
    if (self->intent_serial &&
        (g_strcmp0(self->intent_owner, cad_call_watch_get_owner(self->watch)) ||
         self->intent_serial != cad_call_watch_get_call_serial(self->watch, self->intent_call))) {
        self->intent_serial = 0;
        g_clear_pointer(&self->intent_owner, g_free);
        g_clear_pointer(&self->intent_call, g_free);
    }
}

static void remember_mute_intent(CadRouteOwner *self, gboolean muted)
{
    const char *path = self->phase == IDLE ? cad_call_watch_get_path(self->watch) : self->call;
    const char *owner = cad_call_watch_get_owner(self->watch);
    guint64 serial;
    if (!path && self->phase == IDLE)
        path = cad_call_watch_get_live_path(self->watch);
    serial = cad_call_watch_get_call_serial(self->watch, path);
    if (!owner || !serial)
        return;
    g_free(self->intent_owner);
    self->intent_owner = g_strdup(owner);
    g_free(self->intent_call);
    self->intent_call = g_strdup(path);
    self->intent_serial = serial;
    self->intent_muted = muted;
}

static gboolean same_call(CadRouteOwner *self)
{
    return cad_call_watch_is_ready(self->watch) && !identity_lost(self);
}

static void fail_unknown(CadRouteOwner *self)
{
    cad_route_disconnect(&self->control);
    self->phase = FAILED;
    finish_waiters(self, FALSE);
    publish(self);
}

static void lost(CadRouteClient *client, CadRouteOwner *self)
{
    if (client != self->client)
        return;
    if (self->phase == BINDING || self->phase == RECOVERING) {
        /* bind does not open PCM or change any control. */
        self->drained = TRUE;
    } else {
        fail_unknown(self);
    }
    schedule(self);
}

static void forget_lost_headset(CadRouteOwner *self)
{
    /* The Pulse card and default sink can outlive the duplex endpoints.
     * Discard only the lost selection, preserving newer output choices. */
    if (self->media_card == self->active_headset->card)
        self->follow_media = FALSE;
    if (same_headset(self->wanted_headset, self->active_headset)) {
        g_clear_pointer(&self->wanted_headset, cad_headset_free);
        self->wanted_route = self->control.phone_route;
    }
    for (guint i = 0; self->headsets && i < self->headsets->len; i++) {
        if (same_headset(g_ptr_array_index(self->headsets, i), self->active_headset)) {
            g_ptr_array_remove_index(self->headsets, i);
            break;
        }
    }
}

static void drained(CadRouteClient *client, CadRouteOwner *self)
{
    if (client == self->client) {
        self->drained = TRUE;
        if (self->audio_lost && !self->ending && !identity_lost(self)) {
            /* The executor can independently drain after provider loss.
             * That proves cleanup, not termination of the modem call. */
            self->resume_native = TRUE;
        } else if (!self->ending && !self->recovered && self->phase == ACTIVE &&
                   self->headset_lease && !identity_lost(self)) {
            /* The executor independently closed BOTH modem streams and
             * restored native controls. Requalify the live call once before
             * restoring audible phone audio; an unproven socket loss never
             * enters this path. */
            self->resume_native = self->recovered = TRUE;
            forget_lost_headset(self);
            self->recovery_route = self->control.requested == CAD_ROUTE_SPEAKER ||
                                           self->control.requested == CAD_ROUTE_EARPIECE
                                       ? self->control.requested
                                       : self->control.phone_route;
        } else {
            self->ending = TRUE;
        }
        schedule(self);
    }
}

static void forget_client(CadRouteOwner *self)
{
    if (self->client)
        g_signal_handlers_disconnect_by_data(self->client, self);
    g_clear_object(&self->client);
}

static gboolean retry_recovery(gpointer data)
{
    CadRouteOwner *self = data;
    self->recovery_retry = 0;
    schedule(self);
    return G_SOURCE_REMOVE;
}

static void return_native(CadRouteOwner *self)
{
    /* A failed optional connection before any hardware command leaves the
     * existing native call intact. Do not repeatedly retry the same call.
     */
    forget_client(self);
    self->rejected_epoch = self->epoch;
    self->phase = IDLE;
    finish_waiters(self, FALSE);
    publish(self);
}

static void media(CadRouteOwner *self)
{
    if (self->ending || identity_lost(self))
        g_clear_handle_id(&self->recovery_retry, g_source_remove);
    if (self->headset_lease) {
        /* The root executor has already proved paired PCM closed. Restore
         * the former media profile before releasing the desktop call mode. */
        headset_restore(self);
        return;
    }
    cad_route_disconnect(&self->control);
    g_assert(cad_route_reset_drained(&self->control));
    forget_client(self);
    if (self->audio_lost && !self->ending && !identity_lost(self)) {
        /* A missing audio provider does not end the modem call. The executor
         * has proved paired PCM drained; keep the call and explicit mute
         * identity until a usable replacement provider can be qualified. */
        self->resume_native = TRUE;
        self->phase = AUDIO_WAIT;
        finish_waiters(self, FALSE);
        publish(self);
        schedule(self);
        return;
    }
    if (self->resume_native && !self->ending && !identity_lost(self) &&
        (cad_pulse_get_audio_mode() == CALL_AUDIO_MODE_CALL ||
         (cad_pulse_get_audio_mode() == CALL_AUDIO_MODE_DEFAULT &&
          !self->recovery_mode_attempted))) {
        GVariantBuilder params;
        g_autoptr(GError) error = NULL;
        if (!cad_call_watch_is_ready(self->watch)) {
            /* An unrelated waiting-call proxy can temporarily delay watch
             * readiness without ending the established call identity. */
            self->phase = RECOVERING;
            publish(self);
            return;
        }
        self->resume_native = FALSE;
        g_clear_pointer(&self->wanted_headset, cad_headset_free);
        if (self->wanted_route != CAD_ROUTE_SPEAKER && self->wanted_route != CAD_ROUTE_EARPIECE)
            self->wanted_route = self->recovery_route;
        ++self->recovery_attempts;
        self->client = cad_route_client_new(self->socket_path, self->server_uid, &error);
        if (self->client) {
            g_clear_handle_id(&self->recovery_retry, g_source_remove);
            self->recovery_attempts = 0;
            g_signal_connect_object(self->client, "lost", G_CALLBACK(lost), self, 0);
            g_signal_connect_object(self->client, "drained", G_CALLBACK(drained), self, 0);
            g_variant_builder_init(&params, G_VARIANT_TYPE_VARDICT);
            g_variant_builder_add(&params, "{sv}", "call", g_variant_new_string(self->call));
            self->phase = RECOVERING;
            self->drained = FALSE;
            root(self, REBIND, "bind", g_variant_builder_end(&params));
            return;
        }
        /* A transient local socket failure does not end a positively drained
         * call. Retry connection only; every successful connection still
         * needs the executor's exact-call and runtime qualification. */
        self->audio_lost = self->resume_native = TRUE;
        self->phase = AUDIO_WAIT;
        finish_waiters(self, FALSE);
        if (self->recovery_attempts < RECOVERY_CONNECT_ATTEMPTS && !self->recovery_retry)
            self->recovery_retry = g_timeout_add(1000, retry_recovery, self);
        publish(self);
        return;
    }
    self->resume_native = FALSE;
    const char *next = cad_call_watch_get_path(self->watch);
    if (self->ending && next && g_strcmp0(self->call, next) &&
        !g_strcmp0(self->modem_owner, cad_call_watch_get_owner(self->watch)) &&
        cad_call_watch_is_ready(self->watch) &&
        cad_pulse_get_audio_mode() == CALL_AUDIO_MODE_CALL) {
        /* The former PCM and headset leases have drained. Start a fresh
         * qualification for the selected call without switching Pulse to
         * media mode underneath the other participant. */
        self->rejected_epoch = self->epoch;
        self->phase = IDLE;
        self->drained = self->audio_lost = FALSE;
        finish_waiters(self, FALSE);
        publish(self);
        schedule(self);
        return;
    }
    self->phase = MEDIA;
    native(self, DEFAULT_MODE, CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
}

static gboolean completed(gpointer data)
{
    Completion *done = data;
    CadRouteOwner *self = done->self;
    self->busy = FALSE;
    if (done->step == HEADSET_RESTORE) {
        if (!done->success && cad_headset_lease_has_pending_profile(self->headset_lease))
            g_hash_table_add(self->blocked_headsets, headset_key(self->active_headset));
        /* Headset profile restoration is independent of the positively
         * drained modem PCM. Preserve a newer external profile on failure. */
        g_clear_pointer(&self->headset_lease, cad_headset_lease_unref);
        g_clear_pointer(&self->active_headset, cad_headset_free);
        g_clear_pointer(&self->headset_ready, cad_native_ready_free);
        if (self->drained) {
            media(self);
        } else if (!self->ending && !identity_lost(self)) {
            cad_route_complete(&self->control, self->action.serial, TRUE);
            schedule(self);
        } else {
            schedule(self);
        }
        return G_SOURCE_REMOVE;
    }
    if (done->step == DEFAULT_MODE && self->media) {
        self->busy = TRUE;
        self->media_ready = done->success;
        cad_media_policy_end_async(self->media, output_done, completion_new(self, MEDIA_OUTPUT));
        return G_SOURCE_REMOVE;
    }
    if (done->step == DEFAULT_MODE || done->step == MEDIA_OUTPUT) {
        if (done->step == MEDIA_OUTPUT)
            done->success = done->success && self->media_ready;
        self->rejected_epoch = self->epoch;
        self->phase = IDLE; /* Cleanup is proven even if the media server is down. */
        self->drained = FALSE;
        self->audio_lost = FALSE;
        finish_waiters(self, done->success);
        /* Keep the rejected identity if Pulse failed to leave CALL mode. */
        publish(self);
        schedule(self);
        return G_SOURCE_REMOVE;
    }
    if (done->step == INITIAL_OUTPUT) {
        if (!done->success)
            self->ending = TRUE;
        schedule(self);
        return G_SOURCE_REMOVE;
    }
    if ((done->step == CONFIRM || done->step == BIND) && (!done->success || self->drained) &&
        !self->ending && !identity_lost(self)) {
        if (self->audio_lost) {
            /* Confirmation and binding do not open PCM. */
            self->drained = TRUE;
            media(self);
            return G_SOURCE_REMOVE;
        }
        return_native(self);
        return G_SOURCE_REMOVE;
    }
    if (self->drained) {
        media(self);
        return G_SOURCE_REMOVE;
    }
    if (self->phase == FAILED)
        return G_SOURCE_REMOVE;
    if (done->step == CONFIRM) {
        if (!done->success) {
            if (self->ending || identity_lost(self))
                media(self); /* No executor was bound. */
            else
                return_native(self);
        } else {
            self->initial_source = cad_pulse_get_source_id();
            self->confirmed = TRUE;
            schedule(self);
        }
        return G_SOURCE_REMOVE;
    }
    if (done->step == REBIND) {
        if (!done->success) {
            /* Read-only binding failed. No replacement PCM was opened. */
            self->drained = TRUE;
            if (!self->audio_lost)
                self->ending = TRUE;
            media(self);
        } else if (!self->audio_lost && !self->ending && !identity_lost(self)) {
            self->phase = ACTIVE;
            g_assert(cad_route_begin_recovery(&self->control, self->epoch, self->wanted_route,
                                              self->wanted_muted));
            schedule(self);
        } else {
            schedule(self);
        }
        return G_SOURCE_REMOVE;
    }
    if (done->step == RELEASE) {
        if (done->success && cad_route_client_is_drained(self->client)) {
            self->drained = TRUE;
            media(self);
        } else
            fail_unknown(self);
        return G_SOURCE_REMOVE;
    }
    if (done->step == CALL_MODE) {
        /* Transmit is held by the executor while profile selection restores
         * fresh native endpoints and possibly saved source state. Only the
         * subsequent explicit source/root mute sequence releases that hold. */
        if (!done->success)
            self->audio_lost = TRUE;
        if (!self->audio_lost && !self->ending && !identity_lost(self))
            native(self, PROFILE, CAD_OPERATION_ENABLE_SPEAKER,
                   self->action.route == CAD_ROUTE_SPEAKER);
        else
            schedule(self);
        return G_SOURCE_REMOVE;
    }
    if (self->audio_lost && !self->ending && !identity_lost(self)) {
        schedule(self);
        return G_SOURCE_REMOVE;
    }
    /* Endpoint removal can race a desktop callback. Once a drain is
     * required, finish the obsolete action without starting another write
     * or releasing TX. A failed executor command still takes the error path. */
    if (!self->ending && !identity_lost(self) && self->control.must_drain &&
        self->action.route == CAD_ROUTE_BLUETOOTH &&
        (done->step == HEADSET_READY || done->step == HEADSET_OUTPUT ||
         done->step == SOURCE_MUTE || (done->step == HEADSET_HOLD && done->success))) {
        cad_route_complete(&self->control, self->action.serial, TRUE);
        schedule(self);
        return G_SOURCE_REMOVE;
    }
    if (!done->success) {
        self->ending = TRUE;
        if (done->step == BIND)
            self->drained = TRUE;
        else
            cad_route_disconnect(&self->control);
        finish_waiters(self, FALSE);
        schedule(self);
        return G_SOURCE_REMOVE;
    }
    if (done->step == BIND) {
        self->bound = TRUE;
    } else if (!self->ending && !identity_lost(self)) {
        if (done->step == QUIESCE && self->headset_lease) {
            headset_restore(self);
            return G_SOURCE_REMOVE;
        }
        if (done->step == HEADSET_READY && self->media) {
            output(self, HEADSET_OUTPUT);
            return G_SOURCE_REMOVE;
        }
        if (done->step == HEADSET_READY || done->step == HEADSET_OUTPUT) {
            GVariantBuilder params;
            if (self->control.must_drain || self->control.requested != CAD_ROUTE_BLUETOOTH) {
                /* A newer route won during profile setup. Restore this lease
                 * through quiesce, without opening obsolete headset PCM. */
                cad_route_complete(&self->control, self->action.serial, TRUE);
                schedule(self);
                return G_SOURCE_REMOVE;
            }
            g_variant_builder_init(&params, G_VARIANT_TYPE_VARDICT);
            g_variant_builder_add(&params, "{sv}", "source",
                                  g_variant_new_string(pa_proplist_gets(
                                      self->headset_ready->source_properties, "object.serial")));
            g_variant_builder_add(&params, "{sv}", "sink",
                                  g_variant_new_string(pa_proplist_gets(
                                      self->headset_ready->sink_properties, "object.serial")));
            root(self, HEADSET_PCM, "prepare", g_variant_builder_end(&params));
            return G_SOURCE_REMOVE;
        }
        if (done->step == RESTORE) {
            if (cad_pulse_get_audio_mode() == CALL_AUDIO_MODE_DEFAULT) {
                self->recovery_mode_attempted = TRUE;
                native(self, CALL_MODE, CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_CALL);
            } else {
                native(self, PROFILE, CAD_OPERATION_ENABLE_SPEAKER,
                       self->action.route == CAD_ROUTE_SPEAKER);
            }
            return G_SOURCE_REMOVE;
        }
        if (done->step == PROFILE && self->media) {
            output(self, NATIVE_OUTPUT);
            return G_SOURCE_REMOVE;
        }
        if (done->step == HEADSET_HOLD) {
            headset_mute(self);
            return G_SOURCE_REMOVE;
        }
        if (done->step == SOURCE_MUTE &&
            !(self->action.route == CAD_ROUTE_BLUETOOTH && self->action.muted)) {
            GVariantBuilder params;
            g_variant_builder_init(&params, G_VARIANT_TYPE_VARDICT);
            g_variant_builder_add(&params, "{sv}", "muted",
                                  g_variant_new_boolean(self->action.muted));
            root(self, MUTE, "mute", g_variant_builder_end(&params));
            return G_SOURCE_REMOVE;
        }
        cad_route_complete(&self->control, self->action.serial, TRUE);
    }
    schedule(self);
    return G_SOURCE_REMOVE;
}

static void completion_free(gpointer data)
{
    Completion *done = data;
    g_object_unref(done->self);
    g_free(done);
}

static Completion *completion_new(CadRouteOwner *self, Step step)
{
    Completion *done = g_new0(Completion, 1);
    done->self = g_object_ref(self);
    done->step = step;
    self->busy = TRUE;
    return done;
}

static void output_done(GObject *object, GAsyncResult *result, gpointer data)
{
    Completion *done = data;
    done->success = cad_media_policy_route_finish(CAD_MEDIA_POLICY(object), result, NULL);
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, completed, done, completion_free);
}

static void output(CadRouteOwner *self, Step step)
{
    gboolean headset = step == HEADSET_OUTPUT ||
                       (step == INITIAL_OUTPUT && self->control.route == CAD_ROUTE_BLUETOOTH);
    guint32 sink = headset ? self->headset_ready->sink : cad_pulse_get_sink_id();
    guint32 source = headset ? self->headset_ready->source : cad_pulse_get_source_id();
    self->output_sink = sink;
    self->output_source = source;
    self->busy = TRUE;
    cad_media_policy_route_async(self->media, sink, source, output_done,
                                 completion_new(self, step));
}

static void native_done(CadOperation *op)
{
    Completion *done = op->user_data;
    done->success = op->success;
    /* Pulse frees and publishes only after the callback returns. */
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, completed, done, completion_free);
}

static void root_done(GObject *object, GAsyncResult *result, gpointer data)
{
    Completion *done = data;
    done->success = cad_route_client_request_finish(CAD_ROUTE_CLIENT(object), result, NULL);
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, completed, done, completion_free);
}

static void root(CadRouteOwner *self, Step step, const char *operation, GVariant *parameters)
{
    g_autoptr(GVariant) fields = g_variant_ref_sink(
        parameters ? parameters : g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0));
    cad_route_client_request(self->client, operation, fields, root_done,
                             completion_new(self, step));
}

static void native(CadRouteOwner *self, Step step, CadOperationType type, guint value)
{
    CadOperation *op = g_new0(CadOperation, 1);
    op->type = type;
    op->value = GUINT_TO_POINTER(value);
    op->callback = native_done;
    op->user_data = completion_new(self, step);
    switch (type) {
    case CAD_OPERATION_SELECT_MODE:
        cad_pulse_select_mode(value, op);
        break;
    case CAD_OPERATION_ENABLE_SPEAKER:
        if (step == CONFIRM)
            cad_pulse_confirm_speaker(value, op);
        else
            cad_pulse_enable_speaker(value, op);
        break;
    case CAD_OPERATION_MUTE_MIC:
        cad_pulse_mute_mic(value, op);
        break;
    default:
        g_assert_not_reached();
    }
}

static void headset_done(GObject *object, GAsyncResult *result, gpointer data)
{
    Completion *done = data;
    CadRouteOwner *self = done->self;
    g_autoptr(GError) error = NULL;
    if (done->step == HEADSET_READY) {
        self->headset_ready = cad_headset_prepare_finish(result, &error);
        done->success = self->headset_ready != NULL;
    } else if (done->step == HEADSET_RESTORE) {
        done->success = cad_headset_restore_finish(result, NULL);
    } else {
        done->success = cad_headset_mute_finish(result, &error);
    }
    /* A card lookup or source mute can see the loss before Pulse sends
     * REMOVE. Keep the same drain ordering for either notification. */
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
        forget_lost_headset(self);
        cad_route_headset_lost(&self->control);
    }
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, completed, done, completion_free);
}

static void headset_restore(CadRouteOwner *self)
{
    cad_headset_restore_async(self->headset_lease, NULL, headset_done,
                              completion_new(self, HEADSET_RESTORE));
}

static void headset_prepare(CadRouteOwner *self)
{
    Completion *done = completion_new(self, HEADSET_READY);
    pa_context *context = cad_pulse_get_context();
    if (!self->wanted_headset || context != self->headset_context || !context ||
        headset_blocked(self, self->wanted_headset)) {
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, completed, done, completion_free);
        return;
    }
    self->active_headset = cad_headset_copy(self->wanted_headset);
    self->headset_lease = cad_headset_lease_new(context, self->active_headset);
    cad_headset_prepare_async(self->headset_lease, NULL, headset_done, done);
}

static void headset_mute(CadRouteOwner *self)
{
    cad_headset_mute_async(self->headset_lease, self->headset_ready, self->action.muted, NULL,
                           headset_done, completion_new(self, SOURCE_MUTE));
}

static gboolean pump(gpointer data)
{
    CadRouteOwner *self = data;
    self->idle = 0;
    refresh_mute_intent(self);
    if (self->busy || self->phase == MEDIA)
        return G_SOURCE_REMOVE;
    if (self->phase == AUDIO_WAIT) {
        if (self->ending || identity_lost(self)) {
            self->audio_lost = FALSE;
            media(self);
        } else if (self->recovery_attempts >= RECOVERY_CONNECT_ATTEMPTS) {
            finish_waiters(self, FALSE);
        } else if (!self->recovery_retry && same_call(self) && cad_pulse_is_idle() &&
                   cad_pulse_get_speaker_state() != CALL_AUDIO_SPEAKER_UNKNOWN &&
                   cad_pulse_get_mic_state() != CALL_AUDIO_MIC_UNKNOWN) {
            if (cad_pulse_get_audio_mode() == CALL_AUDIO_MODE_CALL ||
                (cad_pulse_get_audio_mode() == CALL_AUDIO_MODE_DEFAULT &&
                 !self->recovery_mode_attempted)) {
                self->audio_lost = FALSE;
                media(self);
            }
        }
        return G_SOURCE_REMOVE;
    }
    if (self->phase != IDLE && self->drained) {
        media(self);
        return G_SOURCE_REMOVE;
    }
    if (self->phase == FAILED)
        return G_SOURCE_REMOVE;
    if (self->phase == IDLE) {
        const char *path = cad_call_watch_get_path(self->watch);
        guint64 epoch = cad_call_watch_get_epoch(self->watch);
        CallAudioSpeakerState speaker = cad_pulse_get_speaker_state();
        CallAudioMicState mic = cad_pulse_get_mic_state();
        if (!path || !cad_pulse_is_idle() || !cad_call_watch_is_ready(self->watch) ||
            (self->rejected_epoch && !identity_lost(self)) ||
            cad_pulse_get_audio_mode() != CALL_AUDIO_MODE_CALL ||
            speaker == CALL_AUDIO_SPEAKER_UNKNOWN || mic == CALL_AUDIO_MIC_UNKNOWN)
            return G_SOURCE_REMOVE;
        g_free(self->call);
        self->call = g_strdup(path);
        g_free(self->modem_owner);
        self->modem_owner = g_strdup(cad_call_watch_get_owner(self->watch));
        self->epoch = epoch;
        self->call_serial = cad_call_watch_get_call_serial(self->watch, path);
        self->confirmed = self->bound = FALSE;
        self->initial_route = self->wanted_route =
            speaker == CALL_AUDIO_SPEAKER_ON ? CAD_ROUTE_SPEAKER : CAD_ROUTE_EARPIECE;
        self->follow_media = FALSE;
        g_clear_pointer(&self->wanted_headset, cad_headset_free);
        if (self->media) {
            guint32 card;
            cad_media_policy_begin(self->media);
            /* Ordinary phone media uses speakers; new phone calls use the
             * receiver. Preserve the selected Bluetooth device separately. */
            self->wanted_route = CAD_ROUTE_EARPIECE;
            card = cad_media_policy_get_card(self->media);
            self->media_card = card;
            self->media_speaker = FALSE;
            self->follow_media = TRUE;
            for (guint i = 0; self->headsets && i < self->headsets->len; i++) {
                CadHeadset *headset = g_ptr_array_index(self->headsets, i);
                if (headset->card == card && !headset_blocked(self, headset)) {
                    self->wanted_headset = cad_headset_copy(headset);
                    self->wanted_route = CAD_ROUTE_BLUETOOTH;
                    break;
                }
            }
        }
        self->output_sink = self->output_source = PA_INVALID_INDEX;
        self->initial_muted = mic == CALL_AUDIO_MIC_OFF;
        self->wanted_muted = self->intent_serial == self->call_serial &&
                             !g_strcmp0(self->intent_owner, self->modem_owner) &&
                             !g_strcmp0(self->intent_call, self->call) && self->intent_muted;
        self->ending = self->drained = self->resume_native = self->recovered = self->audio_lost =
            FALSE;
        self->recovery_mode_attempted = FALSE;
        self->recovery_attempts = 0;
        self->phase = CONFIRMING;
        native(self, CONFIRM, CAD_OPERATION_ENABLE_SPEAKER, speaker == CALL_AUDIO_SPEAKER_ON);
        publish(self);
        return G_SOURCE_REMOVE;
    }
    if (identity_lost(self))
        self->ending = TRUE;
    if (self->phase == CONFIRMING) {
        if (self->ending || self->audio_lost) {
            self->drained = TRUE;
            media(self); /* Confirmation has no executor side effect. */
        } else if (self->confirmed && same_call(self)) {
            g_autoptr(GError) error = NULL;
            GVariantBuilder params;
            self->client = cad_route_client_new(self->socket_path, self->server_uid, &error);
            if (!self->client) {
                return_native(self);
                return G_SOURCE_REMOVE;
            }
            g_signal_connect_object(self->client, "lost", G_CALLBACK(lost), self, 0);
            g_signal_connect_object(self->client, "drained", G_CALLBACK(drained), self, 0);
            g_variant_builder_init(&params, G_VARIANT_TYPE_VARDICT);
            g_variant_builder_add(&params, "{sv}", "call", g_variant_new_string(self->call));
            self->phase = BINDING;
            root(self, BIND, "bind", g_variant_builder_end(&params));
        }
        return G_SOURCE_REMOVE;
    }
    if (self->ending || self->audio_lost) {
        self->phase = RELEASING;
        cad_route_end(&self->control);
        /* release permits a terminated call; quiesce requires an active one. */
        root(self, RELEASE, "release", NULL);
        publish(self);
        return G_SOURCE_REMOVE;
    }
    if (self->phase == BINDING && self->bound && same_call(self)) {
        CallAudioMicState mic;
        CallAudioSpeakerState speaker;

        /* A query issued before ownership has no controller token. Drain it
         * before adopting its mute state; hangup above must never wait here. */
        if (!cad_pulse_is_idle())
            return G_SOURCE_REMOVE;
        mic = cad_pulse_get_mic_state();
        speaker = cad_pulse_get_speaker_state();
        if (mic == CALL_AUDIO_MIC_UNKNOWN || cad_pulse_get_audio_mode() != CALL_AUDIO_MODE_CALL ||
            self->initial_source != cad_pulse_get_source_id() ||
            speaker != (self->initial_route == CAD_ROUTE_SPEAKER ? CALL_AUDIO_SPEAKER_ON
                                                                 : CALL_AUDIO_SPEAKER_OFF)) {
            self->ending = TRUE;
            schedule(self);
            return G_SOURCE_REMOVE;
        }
        /* Profile initialization and prior cleanup may mute the source. That
         * observation is an application baseline, not new-call user intent. */
        self->initial_muted = mic == CALL_AUDIO_MIC_OFF;
        self->phase = ACTIVE;
        g_assert(
            cad_route_begin(&self->control, self->epoch, self->initial_route, self->initial_muted));
        cad_route_select(&self->control, self->wanted_route, self->wanted_headset != NULL);
        cad_route_set_muted(&self->control, self->wanted_muted);
    }
    if (self->phase != ACTIVE || !same_call(self))
        return G_SOURCE_REMOVE;
    follow_media_route(self);
    if (!cad_route_next(&self->control, &self->action)) {
        if (self->media && self->control.route != CAD_ROUTE_UNKNOWN &&
            (self->output_sink != (self->control.route == CAD_ROUTE_BLUETOOTH
                                       ? self->headset_ready->sink
                                       : cad_pulse_get_sink_id()) ||
             self->output_source != cad_route_owner_get_source(self))) {
            output(self, INITIAL_OUTPUT);
            return G_SOURCE_REMOVE;
        }
        finish_waiters(self, !self->control.failed);
        publish(self);
        return G_SOURCE_REMOVE;
    }
    switch (self->action.kind) {
    case CAD_ROUTE_QUIESCE:
        root(self, QUIESCE, "quiesce", NULL);
        break;
    case CAD_ROUTE_PREPARE:
        if (self->action.route == CAD_ROUTE_BLUETOOTH)
            headset_prepare(self);
        else
            root(self, RESTORE, "restore", NULL);
        break;
    case CAD_ROUTE_APPLY_MUTE:
        if (self->action.route == CAD_ROUTE_BLUETOOTH && self->action.muted) {
            GVariantBuilder params;
            /* Stop the transmit bridge before waiting for a Pulse source ACK.
             * Unmute uses the inverse order: source first, bridge last. */
            g_variant_builder_init(&params, G_VARIANT_TYPE_VARDICT);
            g_variant_builder_add(&params, "{sv}", "muted", g_variant_new_boolean(TRUE));
            root(self, HEADSET_HOLD, "mute", g_variant_builder_end(&params));
        } else if (self->action.route == CAD_ROUTE_BLUETOOTH)
            headset_mute(self);
        else
            native(self, SOURCE_MUTE, CAD_OPERATION_MUTE_MIC, self->action.muted);
        break;
    case CAD_ROUTE_RELEASE:
    default:
        g_assert_not_reached();
    }
    publish(self);
    return G_SOURCE_REMOVE;
}

static void schedule(CadRouteOwner *self)
{
    if (!self->idle)
        self->idle =
            g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, pump, g_object_ref(self), g_object_unref);
}

static void watch_changed(CadCallWatch *watch, CadRouteOwner *self)
{
    attach_media(self);
    if (self->media && self->phase == IDLE && cad_call_watch_get_live_path(watch))
        cad_media_policy_begin(self->media);
    else if (self->media && self->phase == IDLE && cad_call_watch_is_ready(watch) &&
             !cad_call_watch_get_live_path(watch))
        cad_media_policy_end_async(self->media, NULL, NULL);
    refresh_mute_intent(self);
    if (self->phase != IDLE && identity_lost(self))
        self->ending = TRUE;
    schedule(self);
}

gboolean cad_route_owner_handle(CadRouteOwner *self, CadOperation *op)
{
    guint value = GPOINTER_TO_UINT(op->value);
    if (!cad_route_owner_is_engaged(self)) {
        /* A dialer can mute while dialing, before ACTIVE or Pulse readiness.
         * Native Pulse still executes it; retain the explicit call identity
         * so a later profile snapshot cannot erase the request. */
        if (self && op->type == CAD_OPERATION_MUTE_MIC)
            remember_mute_intent(self, value == CALL_AUDIO_MIC_OFF);
        return FALSE;
    }
    if (self->phase == FAILED || self->phase == MEDIA || self->ending) {
        reply(op, FALSE);
        return TRUE;
    }
    switch (op->type) {
    case CAD_OPERATION_SELECT_MODE:
        if (value == CALL_AUDIO_MODE_DEFAULT)
            self->ending = TRUE;
        break;
    case CAD_OPERATION_ENABLE_SPEAKER:
        self->follow_media = FALSE;
        g_clear_pointer(&self->wanted_headset, cad_headset_free);
        self->wanted_route = value ? CAD_ROUTE_SPEAKER : CAD_ROUTE_EARPIECE;
        if (self->resume_native || self->audio_lost)
            self->recovery_route = self->wanted_route;
        if (self->phase == ACTIVE)
            cad_route_select(&self->control, self->wanted_route, FALSE);
        break;
    case CAD_OPERATION_MUTE_MIC:
        self->wanted_muted = value == CALL_AUDIO_MIC_OFF;
        remember_mute_intent(self, self->wanted_muted);
        if (self->phase == ACTIVE)
            cad_route_set_muted(&self->control, self->wanted_muted);
        break;
    default:
        reply(op, FALSE);
        return TRUE;
    }
    g_queue_push_tail(&self->waiters, op);
    schedule(self);
    return TRUE;
}

void cad_route_owner_native_changed(CadRouteOwner *self)
{
    if (!self)
        return;
    attach_media(self);
    if (self->phase != IDLE && self->phase != MEDIA && self->phase != FAILED && !self->ending &&
        !identity_lost(self) &&
        (cad_pulse_get_audio_mode() == CALL_AUDIO_MODE_UNKNOWN ||
         (self->phase == ACTIVE && !self->busy && !self->audio_lost &&
          cad_pulse_get_audio_mode() == CALL_AUDIO_MODE_DEFAULT))) {
        if (!self->audio_lost) {
            self->recovery_route = self->control.requested == CAD_ROUTE_SPEAKER ||
                                           self->control.requested == CAD_ROUTE_EARPIECE
                                       ? self->control.requested
                                       : self->control.phone_route;
            if (self->recovery_route != CAD_ROUTE_SPEAKER &&
                self->recovery_route != CAD_ROUTE_EARPIECE)
                self->recovery_route = self->wanted_route == CAD_ROUTE_SPEAKER ||
                                               self->wanted_route == CAD_ROUTE_EARPIECE
                                           ? self->wanted_route
                                           : self->initial_route;
        }
        self->audio_lost = TRUE;
        self->recovery_mode_attempted = FALSE;
        self->recovery_attempts = 0;
        g_clear_handle_id(&self->recovery_retry, g_source_remove);
    }
    schedule(self);
}

static void media_changed(CadMediaPolicy *policy, CadRouteOwner *self)
{
    if (policy != self->media || self->phase == IDLE || self->ending || !same_call(self))
        return;
    /* Retain the selected device while an earlier transaction is busy. Its
     * own output writes can replace the adapter's current snapshot later. */
    self->media_card = cad_media_policy_get_card(policy);
    self->media_speaker = cad_media_policy_get_speaker(policy);
    self->follow_media = TRUE;
    schedule(self);
}

static void follow_media_route(CadRouteOwner *self)
{
    guint32 card = self->media_card;
    if (!self->follow_media || self->phase != ACTIVE || self->busy || self->ending ||
        !same_call(self) || self->control.in_flight || self->control.must_drain ||
        self->control.quiesced)
        return;
    for (guint i = 0; self->headsets && i < self->headsets->len; i++) {
        CadHeadset *headset = g_ptr_array_index(self->headsets, i);
        if (headset->card == card && !headset_blocked(self, headset)) {
            if (self->control.route != CAD_ROUTE_BLUETOOTH ||
                !same_headset(headset, self->active_headset)) {
                g_autofree char *id = g_strconcat("bluetooth:", headset->serial, NULL);
                cad_route_owner_select_async(self, id, NULL, NULL);
                self->follow_media = TRUE;
            }
            return;
        }
    }
    /* Native card profile selection is authoritative in GNOME Sound. The
     * normal serialized transaction reapplies its controls under TX hold. */
    if (card != PA_INVALID_INDEX && self->control.route != CAD_ROUTE_UNKNOWN) {
        CadRoute route = self->media_speaker ? CAD_ROUTE_SPEAKER : CAD_ROUTE_EARPIECE;
        if (route != self->control.route) {
            cad_route_owner_select_async(self, route == CAD_ROUTE_SPEAKER ? "speaker" : "earpiece",
                                         NULL, NULL);
            self->follow_media = TRUE;
        }
    }
}

static void attach_media(CadRouteOwner *self)
{
    CadMediaPolicy *media = cad_pulse_get_media_policy();
    if (media == self->media)
        return;
    self->follow_media = FALSE;
    if (self->media)
        g_signal_handlers_disconnect_by_data(self->media, self);
    g_set_object(&self->media, media);
    if (media) {
        g_signal_connect_object(media, "changed", G_CALLBACK(media_changed), self, 0);
        if (cad_call_watch_get_live_path(self->watch) && !self->ending)
            cad_media_policy_begin(media);
    }
}
gboolean cad_route_owner_is_engaged(CadRouteOwner *self) { return self && self->phase != IDLE; }
CadRoute cad_route_owner_get_route(CadRouteOwner *self)
{
    return self->phase == ACTIVE ? self->control.route : CAD_ROUTE_UNKNOWN;
}
gboolean cad_route_owner_get_muted(CadRouteOwner *self) { return self->wanted_muted; }

typedef struct {
    CadRouteOwner *self;
    pa_context *context;
} HeadsetScan;

static void headsets_listed(GObject *object, GAsyncResult *result, gpointer data)
{
    HeadsetScan *scan = data;
    CadRouteOwner *self = scan->self;
    GPtrArray *cards = cad_headset_list_finish(result, NULL);
    gboolean current =
        scan->context == cad_pulse_get_context() && !g_cancellable_is_cancelled(self->scan_cancel);
    if (current && cards) {
        gboolean found = FALSE;
        guint i;
        g_clear_pointer(&self->headsets, g_ptr_array_unref);
        self->headsets = cards;
        cards = NULL;
        for (i = 0; self->headsets && i < self->headsets->len; i++) {
            CadHeadset *card = g_ptr_array_index(self->headsets, i);
            if (self->active_headset && !g_strcmp0(card->serial, self->active_headset->serial) &&
                !g_strcmp0(card->name, self->active_headset->name))
                found = TRUE;
        }
        if (self->active_headset && !found) {
            forget_lost_headset(self);
            cad_route_headset_lost(&self->control);
            schedule(self);
        }
        publish(self);
        if (self->follow_media)
            schedule(self);
    }
    g_clear_pointer(&cards, g_ptr_array_unref);
    g_clear_object(&self->scan_cancel);
    pa_context_unref(scan->context);
    if (self->scan_again) {
        self->scan_again = FALSE;
        cad_route_owner_refresh_headsets(self);
    }
    g_object_unref(self);
    g_free(scan);
}

void cad_route_owner_refresh_headsets(CadRouteOwner *self)
{
    pa_context *context;
    HeadsetScan *scan;
    if (!self)
        return;
    context = cad_pulse_get_context();
    if (self->headset_context != context) {
        if (self->scan_cancel)
            g_cancellable_cancel(self->scan_cancel);
        g_clear_pointer(&self->headsets, g_ptr_array_unref);
        if (self->headset_context)
            pa_context_unref(self->headset_context);
        self->headset_context = context ? pa_context_ref(context) : NULL;
        publish(self);
    }
    if (self->scan_cancel) {
        self->scan_again = TRUE;
        return;
    }
    if (!context)
        return;
    scan = g_new0(HeadsetScan, 1);
    scan->self = g_object_ref(self);
    scan->context = pa_context_ref(context);
    self->scan_cancel = g_cancellable_new();
    cad_headset_list_async(context, self->scan_cancel, headsets_listed, scan);
}

void cad_route_owner_endpoint_removed(CadRouteOwner *self, gboolean source, guint32 index)
{
    if (!self || !self->headset_ready)
        return;
    if (index == (source ? self->headset_ready->source : self->headset_ready->sink)) {
        forget_lost_headset(self);
        cad_route_headset_lost(&self->control);
        schedule(self);
    }
}

guint32 cad_route_owner_get_source(CadRouteOwner *self)
{
    if (self && self->headset_ready && self->control.route == CAD_ROUTE_BLUETOOTH)
        return self->headset_ready->source;
    return cad_pulse_get_source_id();
}

GVariant *cad_route_owner_get_routes(CadRouteOwner *self)
{
    GVariantBuilder routes;
    guint i;
    g_variant_builder_init(&routes, G_VARIANT_TYPE("a(ss)"));
    if (!self || self->phase != ACTIVE || self->ending || self->control.failed || !same_call(self))
        return g_variant_ref_sink(g_variant_builder_end(&routes));
    g_variant_builder_add(&routes, "(ss)", "earpiece", "Earpiece");
    g_variant_builder_add(&routes, "(ss)", "speaker", "Speaker");
    for (i = 0; self->headsets && i < self->headsets->len; i++) {
        CadHeadset *headset = g_ptr_array_index(self->headsets, i);
        g_autofree char *id = g_strconcat("bluetooth:", headset->serial, NULL);
        if (!headset_blocked(self, headset))
            g_variant_builder_add(&routes, "(ss)", id, headset->label);
    }
    return g_variant_ref_sink(g_variant_builder_end(&routes));
}

char *cad_route_owner_get_route_id(CadRouteOwner *self)
{
    CadRoute route = self ? cad_route_owner_get_route(self) : CAD_ROUTE_UNKNOWN;
    if (route == CAD_ROUTE_EARPIECE)
        return g_strdup("earpiece");
    if (route == CAD_ROUTE_SPEAKER)
        return g_strdup("speaker");
    if (route == CAD_ROUTE_BLUETOOTH && self->active_headset)
        return g_strconcat("bluetooth:", self->active_headset->serial, NULL);
    return g_strdup("");
}

void cad_route_owner_select_async(CadRouteOwner *self, const char *id, GAsyncReadyCallback callback,
                                  gpointer data)
{
    g_autoptr(GTask) task = g_task_new(self, NULL, callback, data);
    CadRoute route = CAD_ROUTE_UNKNOWN;
    CadHeadset *selected = NULL;
    guint i;
    if (!self || self->phase != ACTIVE || self->ending || self->control.failed ||
        !same_call(self)) {
        g_task_return_boolean(task, FALSE);
        return;
    }
    if (!g_strcmp0(id, "earpiece"))
        route = CAD_ROUTE_EARPIECE;
    else if (!g_strcmp0(id, "speaker"))
        route = CAD_ROUTE_SPEAKER;
    else if (id && g_str_has_prefix(id, "bluetooth:")) {
        for (i = 0; self->headsets && i < self->headsets->len; i++) {
            CadHeadset *headset = g_ptr_array_index(self->headsets, i);
            if (!g_strcmp0(id + strlen("bluetooth:"), headset->serial) &&
                !headset_blocked(self, headset)) {
                route = CAD_ROUTE_BLUETOOTH;
                selected = headset;
                break;
            }
        }
    }
    if (route == CAD_ROUTE_UNKNOWN) {
        g_task_return_boolean(task, FALSE);
        return;
    }
    if (selected && !same_headset(selected, self->wanted_headset))
        cad_route_headset_lost(&self->control); /* Also drains a different headset. */
    if (!same_headset(selected, self->wanted_headset)) {
        g_clear_pointer(&self->wanted_headset, cad_headset_free);
        self->wanted_headset = selected ? cad_headset_copy(selected) : NULL;
    }
    self->wanted_route = route;
    if (!cad_route_select(&self->control, route, selected != NULL)) {
        g_task_return_boolean(task, FALSE);
        return;
    }
    self->follow_media = FALSE; /* An explicit Calls choice supersedes GNOME Sound. */
    g_task_set_task_data(task, g_strdup(id), g_free);
    g_queue_push_tail(&self->selections, g_steal_pointer(&task));
    schedule(self);
}

gboolean cad_route_owner_select_finish(CadRouteOwner *self, GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}

gpointer cad_route_owner_observe_begin(CadRouteOwner *self, guint32 source)
{
    Observation *token;
    if (!self || self->phase != ACTIVE || source != cad_route_owner_get_source(self))
        return NULL;
    token = g_new0(Observation, 1);
    if (!cad_route_observation_begin(&self->control, &token->value)) {
        g_free(token);
        return NULL;
    }
    token->self = g_object_ref(self);
    token->source = source;
    return token;
}

void cad_route_owner_observe_end(gpointer data, guint32 source, gboolean muted)
{
    Observation *token = data;
    if (!token)
        return;
    if (source == token->source && source == cad_route_owner_get_source(token->self) &&
        token->self->phase == ACTIVE && !token->self->ending && !identity_lost(token->self) &&
        cad_route_observe_muted(&token->self->control, &token->value, muted)) {
        token->self->wanted_muted = muted;
        remember_mute_intent(token->self, muted);
        schedule(token->self);
    }
    g_object_unref(token->self);
    g_free(token);
}

static void dispose(GObject *object)
{
    CadRouteOwner *self = CAD_ROUTE_OWNER(object);
    g_clear_handle_id(&self->idle, g_source_remove);
    g_clear_handle_id(&self->recovery_retry, g_source_remove);
    forget_client(self);
    if (self->scan_cancel)
        g_cancellable_cancel(self->scan_cancel);
    g_clear_object(&self->watch);
    g_clear_object(&self->media);
    finish_waiters(self, FALSE);
    G_OBJECT_CLASS(cad_route_owner_parent_class)->dispose(object);
}
static void finalize(GObject *object)
{
    CadRouteOwner *self = CAD_ROUTE_OWNER(object);
    g_free(self->socket_path);
    g_free(self->call);
    g_free(self->modem_owner);
    g_free(self->intent_call);
    g_free(self->intent_owner);
    g_clear_pointer(&self->headsets, g_ptr_array_unref);
    g_hash_table_unref(self->blocked_headsets);
    if (self->headset_context)
        pa_context_unref(self->headset_context);
    g_clear_pointer(&self->wanted_headset, cad_headset_free);
    g_clear_pointer(&self->active_headset, cad_headset_free);
    g_clear_pointer(&self->headset_ready, cad_native_ready_free);
    g_clear_pointer(&self->headset_lease, cad_headset_lease_unref);
    G_OBJECT_CLASS(cad_route_owner_parent_class)->finalize(object);
}
static void cad_route_owner_class_init(CadRouteOwnerClass *klass)
{
    GObjectClass *object = G_OBJECT_CLASS(klass);
    object->dispose = dispose;
    object->finalize = finalize;
    changed_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                  NULL, NULL, G_TYPE_NONE, 0);
}
static void cad_route_owner_init(CadRouteOwner *self)
{
    cad_route_init(&self->control);
    g_queue_init(&self->waiters);
    g_queue_init(&self->selections);
    self->blocked_headsets = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
}
CadRouteOwner *cad_route_owner_new(CadCallWatch *watch, const char *path, guint uid)
{
    CadRouteOwner *self = g_object_new(CAD_TYPE_ROUTE_OWNER, NULL);
    self->watch = g_object_ref(watch);
    self->socket_path = g_strdup(path);
    self->server_uid = uid;
    attach_media(self);
    if (self->media && cad_call_watch_get_live_path(watch))
        cad_media_policy_begin(self->media);
    g_signal_connect_object(watch, "changed", G_CALLBACK(watch_changed), self, 0);
    schedule(self);
    cad_route_owner_refresh_headsets(self);
    return self;
}
