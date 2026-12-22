/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cad-pulse.h"
#include "headset.h"
#include "route-client.h"
#include "route-owner.h"
#include <glib/gstdio.h>
#ifdef TEST_MANAGER
#include "cad-manager.h"
#endif

/* Exercise the installed owner against deferred native completions and a
 * deterministic executor. Transport and MM discovery have separate real-bus
 * and real-socket tests; this fixture targets cross-adapter ordering.
 */
struct _CadCallWatch {
    GObject parent;
    guint64 epoch;
    guint64 serial;
    const char *owner;
    gboolean active, held, ready, dialing, waiting, second;
};
G_DEFINE_TYPE(CadCallWatch, cad_call_watch, G_TYPE_OBJECT)
static guint watch_signal;
static void cad_call_watch_class_init(CadCallWatchClass *klass)
{
    watch_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                NULL, NULL, G_TYPE_NONE, 0);
}
static void cad_call_watch_init(CadCallWatch *self)
{
    self->epoch = 1;
    self->serial = 1;
    self->owner = ":1.3";
    self->active = self->ready = TRUE;
}
const char *cad_call_watch_get_path(CadCallWatch *self)
{
    if (self->second && self->ready)
        return "/org/freedesktop/ModemManager1/Call/2";
    return (self->active || self->held) && self->ready ? "/org/freedesktop/ModemManager1/Call/1"
                                                       : NULL;
}
const char *cad_call_watch_get_owner(CadCallWatch *self) { return self->owner; }
const char *cad_call_watch_get_live_path(CadCallWatch *self)
{
    return !self->waiting && (self->active || self->held || self->dialing)
               ? "/org/freedesktop/ModemManager1/Call/1"
               : NULL;
}
guint64 cad_call_watch_get_call_serial(CadCallWatch *self, const char *path)
{
    if (self->second && !g_strcmp0(path, "/org/freedesktop/ModemManager1/Call/2"))
        return self->serial + 1;
    return (self->active || self->held || self->dialing) && path &&
                   !g_strcmp0(path, "/org/freedesktop/ModemManager1/Call/1")
               ? self->serial
               : 0;
}
guint64 cad_call_watch_get_epoch(CadCallWatch *self) { return self->epoch; }
gboolean cad_call_watch_is_ready(CadCallWatch *self) { return self->ready; }

#ifdef TEST_MANAGER
static gboolean manager_dialing;
static CadCallWatch *manager_watch;
CadCallWatch *cad_call_watch_new(GDBusConnection *connection)
{
    manager_watch = g_object_new(CAD_TYPE_CALL_WATCH, NULL);
    manager_watch->active = !manager_dialing;
    manager_watch->dialing = manager_dialing;
    g_object_add_weak_pointer(G_OBJECT(manager_watch), (gpointer *)&manager_watch);
    return manager_watch;
}
#endif

struct _CadRouteClient {
    GObject parent;
    gboolean drained;
};
G_DEFINE_TYPE(CadRouteClient, cad_route_client, G_TYPE_OBJECT)
static guint lost_signal, drained_signal;
static CadRouteClient *live_client;
static GTask *request;
static char *request_name;
static GVariant *request_params;
static GPtrArray *events;
static gboolean unavailable;
static guint connection_attempts;
static void cad_route_client_class_init(CadRouteClientClass *klass)
{
    lost_signal = g_signal_new("lost", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                               NULL, G_TYPE_NONE, 0);
    drained_signal = g_signal_new("drained", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                  NULL, NULL, G_TYPE_NONE, 0);
}
static void cad_route_client_init(CadRouteClient *self) {}
CadRouteClient *cad_route_client_new(const char *path, guint uid, GError **error)
{
    ++connection_attempts;
    if (unavailable)
        return NULL;
    live_client = g_object_new(CAD_TYPE_ROUTE_CLIENT, NULL);
    g_object_add_weak_pointer(G_OBJECT(live_client), (gpointer *)&live_client);
    return live_client;
}
void cad_route_client_close(CadRouteClient *self) {}
gboolean cad_route_client_is_drained(CadRouteClient *self) { return self->drained; }
void cad_route_client_request(CadRouteClient *self, const char *operation, GVariant *params,
                              GAsyncReadyCallback callback, gpointer data)
{
    g_assert_null(request);
    g_assert_nonnull(params);
    g_assert_true(g_variant_is_of_type(params, G_VARIANT_TYPE_VARDICT));
    g_clear_pointer(&request_name, g_free);
    g_clear_pointer(&request_params, g_variant_unref);
    request_name = g_strdup(operation);
    request_params = params ? g_variant_ref_sink(params) : NULL;
    g_ptr_array_add(events, g_strdup(operation));
    request = g_task_new(self, NULL, callback, data);
}
gboolean cad_route_client_request_finish(CadRouteClient *self, GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}

static CadOperation *native_op;
static guint native_value;
static CallAudioMode mode;
static CallAudioSpeakerState speaker;
static CallAudioMicState mic;
static guint32 source = 53;
static gboolean source_query_pending;
#include "owner-media-fixture.c"
CadMediaPolicy *cad_pulse_get_media_policy(void) { return media_policy; }
guint32 cad_pulse_get_sink_id(void) { return 52; }
static void native(CadOperationType type, guint value, CadOperation *op)
{
    g_assert_null(native_op);
    g_assert_cmpint(op->type, ==, type);
    g_ptr_array_add(events, g_strdup_printf("native:%u:%u", type, value));
    native_op = op;
    native_value = value;
}
void cad_pulse_select_mode(CallAudioMode value, CadOperation *op)
{
    native(CAD_OPERATION_SELECT_MODE, value, op);
}
void cad_pulse_enable_speaker(gboolean value, CadOperation *op)
{
    native(CAD_OPERATION_ENABLE_SPEAKER, value, op);
}
void cad_pulse_confirm_speaker(gboolean value, CadOperation *op)
{
    native(CAD_OPERATION_ENABLE_SPEAKER, value, op);
}
void cad_pulse_mute_mic(gboolean value, CadOperation *op)
{
    native(CAD_OPERATION_MUTE_MIC, value, op);
}
CallAudioMode cad_pulse_get_audio_mode(void) { return mode; }
CallAudioSpeakerState cad_pulse_get_speaker_state(void) { return speaker; }
CallAudioMicState cad_pulse_get_mic_state(void) { return mic; }
guint32 cad_pulse_get_source_id(void) { return source; }
gboolean cad_pulse_is_idle(void) { return native_op == NULL && !source_query_pending; }

#include "owner-headset-fixture.c"

static void flush(void)
{
    int count = 0;
    while (g_main_context_iteration(NULL, FALSE))
        g_assert_cmpint(++count, <, 100);
}
static void root_reply(gboolean success)
{
    g_assert_nonnull(request);
    if (success && g_str_equal(request_name, "release"))
        CAD_ROUTE_CLIENT(g_task_get_source_object(request))->drained = TRUE;
    GTask *task = g_steal_pointer(&request);
    g_task_return_boolean(task, success);
    g_object_unref(task);
    flush();
}
static void native_reply(gboolean success)
{
    CadOperation *op = g_steal_pointer(&native_op);
    g_assert_nonnull(op);
    op->success = success;
    op->callback(op);
    /* The real Pulse callback also runs BEFORE publication and freeing. */
    g_assert_null(native_op);
    if (success) {
        guint value = native_value;
        if (op->type == CAD_OPERATION_SELECT_MODE)
            mode = value;
        else if (op->type == CAD_OPERATION_ENABLE_SPEAKER)
            speaker = value;
        else
            mic = value ? CALL_AUDIO_MIC_OFF : CALL_AUDIO_MIC_ON;
    }
    g_free(op);
    flush();
}
static guint replies;
static gboolean last_success;
static void reply(CadOperation *op)
{
    ++replies;
    last_success = op->success;
}
static void command(CadRouteOwner *self, CadOperationType type, guint value)
{
    CadOperation *op = g_new0(CadOperation, 1);
    op->type = type;
    op->value = GUINT_TO_POINTER(value);
    op->callback = reply;
    g_assert_true(cad_route_owner_handle(self, op));
    flush();
}
static void assert_root(const char *name)
{
    g_assert_nonnull(request);
    g_assert_cmpstr(request_name, ==, name);
}
static void assert_native(CadOperationType type, guint value)
{
    g_assert_nonnull(native_op);
    g_assert_cmpint(native_op->type, ==, type);
    g_assert_cmpuint(GPOINTER_TO_UINT(native_op->value), ==, value);
}
static CadRouteOwner *new_owner(CadCallWatch **watch, gboolean muted, gboolean active)
{
    g_assert_null(headset_request);
    g_assert_null(headset_scan);
    headset_context = NULL;
    selection_replies = 0;
    source_query_pending = FALSE;
    mode = CALL_AUDIO_MODE_CALL;
    speaker = CALL_AUDIO_SPEAKER_OFF;
    mic = muted ? CALL_AUDIO_MIC_OFF : CALL_AUDIO_MIC_ON;
    replies = 0;
    last_success = FALSE;
    unavailable = FALSE;
    connection_attempts = 0;
    events = g_ptr_array_new_with_free_func(g_free);
    *watch = g_object_new(CAD_TYPE_CALL_WATCH, NULL);
    (*watch)->active = active;
    (*watch)->dialing = !active;
    return cad_route_owner_new(*watch, "/unused", 0);
}
static CadRouteOwner *start_binding_muted(CadCallWatch **watch, gboolean muted)
{
    CadRouteOwner *owner = new_owner(watch, muted, TRUE);
    flush();
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, FALSE);
    g_assert_null(request);
    native_reply(TRUE);
    assert_root("bind");
    return owner;
}
static CadRouteOwner *start_binding(CadCallWatch **watch)
{
    return start_binding_muted(watch, FALSE);
}
static CadRouteOwner *start(CadCallWatch **watch)
{
    CadRouteOwner *owner = start_binding(watch);
    root_reply(TRUE);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    return owner;
}
static void finish(CadRouteOwner *owner, CadCallWatch *watch)
{
    g_object_unref(owner);
    g_object_unref(watch);
    flush();
    g_assert_null(native_op);
    g_assert_null(request);
    g_assert_null(live_client);
    g_assert_null(headset_request);
    g_assert_null(headset_scan);
    g_assert_cmpuint(headset_refs, ==, 0);
    headset_context = NULL;
    g_clear_pointer(&events, g_ptr_array_unref);
    g_clear_pointer(&request_name, g_free);
    g_clear_pointer(&request_params, g_variant_unref);
}

static void switch_conversation(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    watch->held = TRUE;
    watch->active = FALSE;
    for (int i = 0; i < 2; i++) {
        watch->second = !watch->second;
        ++watch->epoch;
        g_signal_emit(watch, watch_signal, 0);
        flush();
        assert_root("release");
        root_reply(TRUE);
        assert_native(CAD_OPERATION_ENABLE_SPEAKER, FALSE);
        native_reply(TRUE);
        assert_root("bind");
        root_reply(TRUE);
        g_assert_cmpint(mode, ==, CALL_AUDIO_MODE_CALL);
        g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    }
    watch->held = FALSE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_root("release");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(TRUE);
    finish(owner, watch);
}

static void hold_resume_and_remote_hangup(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    native_reply(TRUE);
    root_reply(TRUE);
    g_assert_true(cad_route_owner_get_muted(owner));

    watch->active = FALSE;
    watch->held = TRUE;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    /* Both call views reassert CALL for HELD; this is the existing lease. */
    command(owner, CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_CALL);
    g_assert_true(last_success);
    g_assert_null(request);
    g_assert_null(native_op);
    g_assert_true(cad_route_owner_get_muted(owner));
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);

    watch->held = FALSE;
    watch->active = TRUE;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    g_assert_true(cad_route_owner_get_muted(owner));
    g_assert_null(request);

    /* Remote hangup while held still releases and returns to media mode. */
    watch->held = TRUE;
    watch->active = FALSE;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    watch->held = FALSE;
    watch->dialing = FALSE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_root("release");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(TRUE);
    g_assert_false(cad_route_owner_is_engaged(owner));
    finish(owner, watch);
}
static void route_and_mute(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    command(owner, CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    assert_root("quiesce");
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    g_assert_cmpuint(replies, ==, 0);
    root_reply(TRUE);
    assert_root("restore");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    native_reply(TRUE);
    assert_native(CAD_OPERATION_MUTE_MIC, TRUE);
    native_reply(TRUE);
    assert_root("mute");
    gboolean muted = FALSE;
    g_assert_true(g_variant_lookup(request_params, "muted", "b", &muted));
    g_assert_true(muted);
    root_reply(TRUE);
    g_assert_cmpuint(replies, ==, 2);
    g_assert_true(last_success);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_SPEAKER);
    g_assert_true(cad_route_owner_get_muted(owner));
    finish(owner, watch);
}

static void hangup_during_profile(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    command(owner, CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    root_reply(TRUE);
    root_reply(TRUE);
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    watch->active = FALSE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    g_assert_null(request);
    native_reply(TRUE);
    assert_root("release");
    g_assert_null(native_op);
    root_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(TRUE);
    g_assert_false(cad_route_owner_is_engaged(owner));
    g_assert_false(last_success);
    finish(owner, watch);
}
static void uncertain_loss(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    g_signal_emit(live_client, lost_signal, 0);
    flush();
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_UNKNOWN);
    command(owner, CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    g_assert_false(last_success);
    g_assert_null(native_op);
    g_assert_null(request);
    g_assert_true(cad_route_owner_is_engaged(owner));
    finish(owner, watch);
}
static void drained_during_command(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    assert_native(CAD_OPERATION_MUTE_MIC, TRUE);
    live_client->drained = TRUE;
    g_signal_emit(live_client, drained_signal, 0);
    flush();
    g_assert_null(request);
    native_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(TRUE);
    g_assert_false(cad_route_owner_is_engaged(owner));
    g_assert_false(last_success);
    finish(owner, watch);
}
static void stale_observation(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    gpointer token = cad_route_owner_observe_begin(owner, source);
    g_assert_nonnull(token);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    cad_route_owner_observe_end(token, source, FALSE);
    native_reply(TRUE);
    root_reply(TRUE);
    g_assert_true(cad_route_owner_get_muted(owner));
    token = cad_route_owner_observe_begin(owner, source);
    cad_route_owner_observe_end(token, source, FALSE);
    flush();
    native_reply(TRUE);
    root_reply(TRUE);
    g_assert_false(cad_route_owner_get_muted(owner));
    finish(owner, watch);
}
static void observation_after_call_replacement(gconstpointer data)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    gpointer token = cad_route_owner_observe_begin(owner, source);
    g_assert_nonnull(token);
    if (GPOINTER_TO_UINT(data))
        watch->owner = ":1.4";
    ++watch->serial;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    /* The old query can return before the queued hangup pump. Its mute must
     * not become intent for the replacement call, even at the same path.
     */
    cad_route_owner_observe_end(token, source, TRUE);
    flush();
    assert_root("release");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(TRUE);
    mode = CALL_AUDIO_MODE_CALL;
    cad_route_owner_native_changed(owner);
    flush();
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, FALSE);
    native_reply(TRUE);
    assert_root("bind");
    root_reply(TRUE);
    g_assert_false(cad_route_owner_get_muted(owner));
    finish(owner, watch);
}
static void failed_default_no_readopt(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    command(owner, CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    assert_root("release");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(FALSE);
    g_assert_false(last_success);
    g_assert_false(cad_route_owner_is_engaged(owner));
    g_assert_null(native_op);
    g_assert_null(request);
    g_assert_cmpint(mode, ==, CALL_AUDIO_MODE_CALL);
    finish(owner, watch);
}

static void rejected_bind_while_waiting(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_binding(&watch);
    watch->ready = FALSE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    g_signal_emit(live_client, lost_signal, 0);
    root_reply(FALSE);
    g_assert_null(native_op);
    g_assert_false(cad_route_owner_is_engaged(owner));
    watch->ready = TRUE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    g_assert_null(native_op);
    g_assert_null(request);
    g_assert_cmpint(mode, ==, CALL_AUDIO_MODE_CALL);
    finish(owner, watch);
}

static void waiting_call_refresh(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    watch->ready = FALSE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    g_assert_null(request);
    g_assert_null(native_op);
    command(owner, CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    g_assert_null(request);
    watch->ready = TRUE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_root("quiesce");
    root_reply(TRUE);
    root_reply(TRUE);
    native_reply(TRUE);
    native_reply(TRUE);
    root_reply(TRUE);
    g_assert_true(last_success);
    finish(owner, watch);
}

#ifdef TEST_MANAGER
static GVariant *rpc_result;
static GError *rpc_error;
static gboolean rpc_complete;

static void rpc_done(GObject *object, GAsyncResult *result, gpointer data)
{
    rpc_result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, &rpc_error);
    rpc_complete = TRUE;
}

static void wait_until(gboolean (*condition)(void))
{
    gint64 deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
    while (!condition() && g_get_monotonic_time() < deadline) {
        flush();
        g_usleep(1000);
    }
    g_assert_true(condition());
}
static gboolean have_native(void) { return native_op != NULL; }
static gboolean have_request(void) { return request != NULL; }
static gboolean rpc_finished(void) { return rpc_complete; }
static gboolean have_manager_watch(void) { return manager_watch != NULL; }

static void manager_boundary(gconstpointer data)
{
    gboolean early = GPOINTER_TO_UINT(data);
    g_autoptr(GError) error = NULL;
    const char *address = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    g_assert_nonnull(address);
    g_autoptr(GDBusConnection) server = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    g_assert_no_error(error);
    g_autoptr(GDBusConnection) client =
        g_dbus_connection_new_for_address_sync(address,
                                               G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                                   G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                               NULL, NULL, &error);
    g_assert_no_error(error);
    mode = CALL_AUDIO_MODE_CALL;
    speaker = CALL_AUDIO_SPEAKER_OFF;
    mic = CALL_AUDIO_MIC_ON;
    manager_dialing = early;
    rpc_complete = FALSE;
    events = g_ptr_array_new_with_free_func(g_free);
    CadManager *manager = cad_manager_get_default();
    g_dbus_interface_skeleton_export(G_DBUS_INTERFACE_SKELETON(manager), server,
                                     "/org/mobian_project/CallAudio", &error);
    g_assert_no_error(error);
    if (early) {
        wait_until(have_manager_watch);
        g_dbus_connection_call(client, g_dbus_connection_get_unique_name(server),
                               "/org/mobian_project/CallAudio", "org.mobian_project.CallAudio",
                               "MuteMic", g_variant_new("(b)", TRUE), G_VARIANT_TYPE("(b)"),
                               G_DBUS_CALL_FLAGS_NONE, 2000, NULL, rpc_done, NULL);
        wait_until(have_native);
        g_assert_cmpint(native_op->type, ==, CAD_OPERATION_MUTE_MIC);
        g_assert_cmpuint(native_value, ==, TRUE);
        native_reply(TRUE);
        wait_until(rpc_finished);
        g_assert_no_error(rpc_error);
        gboolean accepted = FALSE;
        g_variant_get(rpc_result, "(b)", &accepted);
        g_assert_true(accepted);
        g_clear_pointer(&rpc_result, g_variant_unref);
        rpc_complete = FALSE;
        /* A later profile read cannot erase the explicit D-Bus request. */
        mic = CALL_AUDIO_MIC_ON;
        manager_watch->active = TRUE;
        manager_watch->dialing = FALSE;
        g_signal_emit(manager_watch, watch_signal, 0);
    }
    wait_until(have_native);
    native_reply(TRUE);
    assert_root("bind");
    root_reply(TRUE);
    if (early) {
        assert_native(CAD_OPERATION_MUTE_MIC, TRUE);
        native_reply(TRUE);
        assert_root("mute");
        root_reply(TRUE);
    }
    g_dbus_connection_call(client, g_dbus_connection_get_unique_name(server),
                           "/org/mobian_project/CallAudio", "org.mobian_project.CallAudio",
                           "SelectRoute", g_variant_new("(s)", "speaker"), G_VARIANT_TYPE("(b)"),
                           G_DBUS_CALL_FLAGS_NONE, 2000, NULL, rpc_done, NULL);
    wait_until(have_request);
    assert_root("quiesce");
    g_assert_false(rpc_complete);
    root_reply(TRUE);
    assert_root("restore");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    native_reply(TRUE);
    assert_native(CAD_OPERATION_MUTE_MIC, early);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    wait_until(rpc_finished);
    g_assert_no_error(rpc_error);
    gboolean success = FALSE;
    g_variant_get(rpc_result, "(b)", &success);
    g_assert_true(success);
    g_clear_pointer(&rpc_result, g_variant_unref);
    rpc_complete = FALSE;
    g_dbus_connection_call(client, g_dbus_connection_get_unique_name(server),
                           "/org/mobian_project/CallAudio", "org.freedesktop.DBus.Properties",
                           "GetAll", g_variant_new("(s)", "org.mobian_project.CallAudio"),
                           G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, rpc_done,
                           NULL);
    wait_until(rpc_finished);
    g_assert_no_error(rpc_error);
    g_autoptr(GVariant) props = g_variant_get_child_value(rpc_result, 0);
    const char *selected_id;
    g_assert_true(g_variant_lookup(props, "SelectedRoute", "&s", &selected_id));
    g_assert_cmpstr(selected_id, ==, "speaker");
    g_autoptr(GVariant) routes =
        g_variant_lookup_value(props, "AvailableRoutes", G_VARIANT_TYPE("a(ss)"));
    g_assert_nonnull(routes);
    g_assert_cmpuint(g_variant_n_children(routes), ==, 2);
    guint value = 255;
    g_assert_true(g_variant_lookup(props, "SpeakerState", "u", &value));
    g_assert_cmpuint(value, ==, CALL_AUDIO_SPEAKER_ON);
    g_assert_true(g_variant_lookup(props, "MicState", "u", &value));
    g_assert_cmpuint(value, ==, early ? CALL_AUDIO_MIC_OFF : CALL_AUDIO_MIC_ON);
    g_clear_pointer(&rpc_result, g_variant_unref);
    g_dbus_interface_skeleton_unexport(G_DBUS_INTERFACE_SKELETON(manager));
    g_object_unref(manager);
    flush();
    g_assert_null(live_client);
    g_clear_pointer(&events, g_ptr_array_unref);
    g_clear_pointer(&request_name, g_free);
    g_clear_pointer(&request_params, g_variant_unref);
}
#endif

static void startup_profile_mute(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_binding_muted(&watch, TRUE);
    g_assert_false(cad_route_owner_get_muted(owner));
    root_reply(TRUE);
    g_assert_false(cad_route_owner_get_muted(owner));
    assert_native(CAD_OPERATION_MUTE_MIC, FALSE);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    finish(owner, watch);
}

static void profile_mute_during_binding(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_binding(&watch);
    mic = CALL_AUDIO_MIC_OFF;
    cad_route_owner_native_changed(owner);
    flush();
    root_reply(TRUE);
    g_assert_false(cad_route_owner_get_muted(owner));
    assert_native(CAD_OPERATION_MUTE_MIC, FALSE);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    finish(owner, watch);
}

static void explicit_mute_during_binding(gconstpointer data)
{
    gboolean confirming = GPOINTER_TO_UINT(data);
    CadCallWatch *watch;
    CadRouteOwner *owner = confirming ? new_owner(&watch, FALSE, TRUE) : start_binding(&watch);
    flush();
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    if (confirming)
        native_reply(TRUE);
    root_reply(TRUE);
    g_assert_true(cad_route_owner_get_muted(owner));
    assert_native(CAD_OPERATION_MUTE_MIC, TRUE);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    g_assert_true(last_success);
    finish(owner, watch);
}

static void early_mute_request(CadRouteOwner *owner, gboolean muted)
{
    CadOperation op = {.type = CAD_OPERATION_MUTE_MIC,
                       .value = GUINT_TO_POINTER(muted ? CALL_AUDIO_MIC_OFF : CALL_AUDIO_MIC_ON)};
    /* The real manager still sends this through native Pulse before adoption. */
    g_assert_false(cad_route_owner_handle(owner, &op));
    mic = muted ? CALL_AUDIO_MIC_OFF : CALL_AUDIO_MIC_ON;
}

static void early_explicit_mute(gconstpointer data)
{
    guint variant = GPOINTER_TO_UINT(data);
    CadCallWatch *watch;
    CadRouteOwner *owner = new_owner(&watch, FALSE, FALSE);
    if (variant == 1)
        watch->ready = FALSE; /* The listed call proxy has not resolved yet. */
    if (variant == 2) {
        watch->active = TRUE;
        watch->waiting = TRUE; /* One active call identifies intent despite a waiting peer. */
    }
    early_mute_request(owner, TRUE);
    /* Profile publication may race a real explicit request before adoption. */
    mic = CALL_AUDIO_MIC_ON;
    watch->active = TRUE;
    watch->dialing = FALSE;
    watch->ready = TRUE;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, FALSE);
    native_reply(TRUE);
    assert_root("bind");
    root_reply(TRUE);
    g_assert_true(cad_route_owner_get_muted(owner));
    assert_native(CAD_OPERATION_MUTE_MIC, TRUE);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    finish(owner, watch);
}

static void expired_early_intent(gconstpointer data)
{
    guint variant = GPOINTER_TO_UINT(data);
    CadCallWatch *watch;
    CadRouteOwner *owner = new_owner(&watch, FALSE, FALSE);
    early_mute_request(owner, TRUE);
    if (variant == 0) {
        watch->dialing = FALSE; /* Termination before it ever became ACTIVE. */
        g_signal_emit(watch, watch_signal, 0);
    } else if (variant == 1) {
        ++watch->serial; /* Removed/relisted path in the same MM process. */
    } else {
        watch->owner = ":1.4"; /* A replacement can reuse both path and serial. */
    }
    watch->active = TRUE;
    watch->dialing = FALSE;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    native_reply(TRUE);
    root_reply(TRUE);
    g_assert_false(cad_route_owner_get_muted(owner));
    assert_native(CAD_OPERATION_MUTE_MIC, FALSE);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    finish(owner, watch);
}

static void consecutive_calls_start_unmuted(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    native_reply(TRUE);
    root_reply(TRUE);
    watch->active = FALSE;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_root("release");
    root_reply(TRUE);
    native_reply(TRUE);
    g_assert_false(cad_route_owner_is_engaged(owner));
    /* Cleanup leaves TX muted. MM may recycle the same object path. */
    mic = CALL_AUDIO_MIC_OFF;
    mode = CALL_AUDIO_MODE_CALL;
    watch->active = TRUE;
    ++watch->serial;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, FALSE);
    native_reply(TRUE);
    assert_root("bind");
    root_reply(TRUE);
    g_assert_false(cad_route_owner_get_muted(owner));
    assert_native(CAD_OPERATION_MUTE_MIC, FALSE);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    finish(owner, watch);
}

static void delayed_mute_during_binding(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_binding(&watch);
    source_query_pending = TRUE;
    root_reply(TRUE);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_UNKNOWN);
    mic = CALL_AUDIO_MIC_OFF;
    source_query_pending = FALSE;
    cad_route_owner_native_changed(owner);
    flush();
    g_assert_false(cad_route_owner_get_muted(owner));
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    assert_native(CAD_OPERATION_MUTE_MIC, FALSE);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    finish(owner, watch);
}

static void hangup_during_binding_query(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_binding(&watch);
    source_query_pending = TRUE;
    root_reply(TRUE);
    watch->active = FALSE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_root("release");
    root_reply(TRUE);
    native_reply(TRUE);
    source_query_pending = FALSE;
    cad_route_owner_native_changed(owner);
    flush();
    g_assert_false(cad_route_owner_is_engaged(owner));
    finish(owner, watch);
}

#include "owner-headset-test.c"

/* Audio recovery uses the headset helpers above. */
#include "owner-audio-recovery-test.c"
#include "owner-media-test.c"

int main(int argc, char **argv)
{
#ifdef TEST_MANAGER
    g_setenv("DBUS_SYSTEM_BUS_ADDRESS", g_getenv("DBUS_SESSION_BUS_ADDRESS"), TRUE);
    g_setenv("CALLAUDIO_ROUTE_EXECUTOR", "/unused", TRUE);
#endif
    g_test_init(&argc, &argv, NULL);
    add_headset_tests();
    add_audio_recovery_tests();
    g_test_add_func("/owner/switch-conversation", switch_conversation);
    g_test_add_func("/owner/hold-resume-and-remote-hangup", hold_resume_and_remote_hangup);
    g_test_add_func("/owner/phone-media-defaults-to-earpiece", phone_media_defaults_to_earpiece);
    g_test_add_data_func("/owner/automatic-headset-unplugged", GINT_TO_POINTER(FALSE),
                         automatic_headset_lost);
    g_test_add_data_func("/owner/automatic-headset-drained", GINT_TO_POINTER(TRUE),
                         automatic_headset_lost);
    g_test_add_func("/owner/headset-missing-during-prepare", headset_missing_during_prepare);
    g_test_add_func("/owner/headset-missing-during-mute", headset_missing_during_mute);
    g_test_add_func("/owner/headset-lost-during-unmute", headset_lost_during_unmute);
    g_test_add_func("/owner/headset-lost-during-output", headset_lost_during_output);
    g_test_add_func("/owner/explicit-speaker-during-loss", explicit_speaker_during_headset_loss);
    g_test_add_func("/owner/automatic-headset-and-system-selection", automatic_headset);
    g_test_add_func("/owner/repair-external-native-profile", native_profile_repair);
    g_test_add_func("/owner/headset-discovered-after-selection",
                    headset_discovered_after_selection);
    g_test_add_func("/owner/media-selection-during-mute", selection_during_mute);
    g_test_add_func("/owner/media-selection-during-output-write", selection_during_output_write);
    g_test_add_func("/owner/explicit-route-after-media-selection",
                    explicit_route_after_media_selection);
    g_test_add_func("/owner/hangup-before-media-discovery", hangup_before_media_discovery);
    g_test_add_func("/owner/route-and-mute", route_and_mute);
    g_test_add_func("/owner/delayed-mute-during-binding", delayed_mute_during_binding);
    g_test_add_func("/owner/hangup-during-binding-query", hangup_during_binding_query);
    g_test_add_func("/owner/startup-profile-mute", startup_profile_mute);
    g_test_add_func("/owner/profile-mute-during-binding", profile_mute_during_binding);
    g_test_add_data_func("/owner/explicit-mute-during-binding", GUINT_TO_POINTER(FALSE),
                         explicit_mute_during_binding);
    g_test_add_data_func("/owner/explicit-mute-during-confirmation", GUINT_TO_POINTER(TRUE),
                         explicit_mute_during_binding);
    g_test_add_data_func("/owner/early-explicit-mute", GUINT_TO_POINTER(0), early_explicit_mute);
    g_test_add_data_func("/owner/early-unresolved-mute", GUINT_TO_POINTER(1), early_explicit_mute);
    g_test_add_data_func("/owner/early-waiting-call-mute", GUINT_TO_POINTER(2),
                         early_explicit_mute);
    g_test_add_data_func("/owner/early-mute-terminated", GUINT_TO_POINTER(0), expired_early_intent);
    g_test_add_data_func("/owner/early-mute-path-reused", GUINT_TO_POINTER(1),
                         expired_early_intent);
    g_test_add_data_func("/owner/early-mute-owner-replaced", GUINT_TO_POINTER(2),
                         expired_early_intent);
    g_test_add_func("/owner/consecutive-calls-start-unmuted", consecutive_calls_start_unmuted);
    g_test_add_func("/owner/hangup-during-profile", hangup_during_profile);
    g_test_add_func("/owner/uncertain-loss", uncertain_loss);
    g_test_add_func("/owner/drained-during-command", drained_during_command);
    g_test_add_func("/owner/stale-observation", stale_observation);
    g_test_add_data_func("/owner/observation-after-call-replacement", GUINT_TO_POINTER(FALSE),
                         observation_after_call_replacement);
    g_test_add_data_func("/owner/observation-after-owner-replacement", GUINT_TO_POINTER(TRUE),
                         observation_after_call_replacement);
    g_test_add_func("/owner/waiting-call-refresh", waiting_call_refresh);
    g_test_add_func("/owner/rejected-bind-while-waiting", rejected_bind_while_waiting);
    g_test_add_func("/owner/failed-default-no-readopt", failed_default_no_readopt);
#ifdef TEST_MANAGER
    g_test_add_data_func("/owner/manager-boundary", GUINT_TO_POINTER(FALSE), manager_boundary);
    g_test_add_data_func("/owner/manager-early-mute", GUINT_TO_POINTER(TRUE), manager_boundary);
#endif
    return g_test_run();
}
