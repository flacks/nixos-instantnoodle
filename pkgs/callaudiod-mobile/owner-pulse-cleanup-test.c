/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main owner_fixture_main
#include "route-owner-test.c"
#undef main

struct _CadPulse {
    guint init_id;
    GList *source_queries, *operations;
    pa_context *ctx;
    int card_id, sink_id, source_id;
    gboolean has_voice_profile, has_exclusive_voice_routes, disposing;
    CallAudioMode requested_mode, audio_mode;
    CallAudioSpeakerState speaker_state;
    CallAudioMicState mic_state;
    GHashTable *sink_ports, *source_ports;
    char *speaker_port, *earpiece_port;
    GObject *manager;
    CadMediaPolicy *media;
};
static CadRouteOwner *cleanup_owner;
static CadPulse *cleanup_pulse;
static void G_GNUC_UNUSED cad_manager_native_changed(void)
{
    mode = cleanup_pulse->audio_mode;
    source_query_pending = cleanup_pulse->source_queries != NULL;
    cad_route_owner_native_changed(cleanup_owner);
}
typedef struct {
    CadPulse *pulse;
    pa_operation *operation;
    gpointer token;
} CadSourceQuery;
void pa_operation_cancel(pa_operation *operation)
{
}
void pa_operation_unref(pa_operation *operation)
{
}
static void cad_manager_observe_mute_end(gpointer token, guint32 index, gboolean muted)
{
    g_assert_null(token);
}
/* PRODUCTION QUERY FREE */
void pa_context_set_state_callback(pa_context *ctx, pa_context_notify_cb_t cb, void *data)
{
}
void pa_context_set_subscribe_callback(pa_context *ctx, pa_context_subscribe_cb_t cb, void *data)
{
}
void pa_context_disconnect(pa_context *ctx)
{
}
static void cad_manager_headsets_changed(void)
{
    cad_route_owner_refresh_headsets(cleanup_owner);
}
static void operation_complete_cb(pa_context *ctx, int success, void *op)
{
    g_assert_not_reached();
}
#define g_object_set(...) ((void)0)
/* PRODUCTION CLEANUP */

#undef g_object_set
static void pulse_loss_while_stable(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    CadPulse pulse = {
        .audio_mode = CALL_AUDIO_MODE_CALL, .card_id = 1, .source_id = 53, .sink_id = 52};
    cleanup_owner = owner;
    cleanup_pulse = &pulse;
    pulseaudio_cleanup(&pulse);
    mode = pulse.audio_mode;
    speaker = pulse.speaker_state;
    mic = pulse.mic_state;
    flush();
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_UNKNOWN);
    assert_root("release");
    root_reply(TRUE);
    g_assert_null(native_op);
    g_assert_null(request);
    g_assert_true(cad_route_owner_is_engaged(owner));
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_UNKNOWN);
    watch->active = FALSE;
    ++watch->serial;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(FALSE);
    g_assert_false(cad_route_owner_is_engaged(owner));
    finish(owner, watch);
}

static void binding_query_drain(gconstpointer data)
{
    gboolean explicit_mute = GPOINTER_TO_UINT(data);
    gboolean requested_mute = !explicit_mute;
    CadCallWatch *watch;
    CadRouteOwner *owner = start_binding(&watch);
    CadPulse pulse = {.audio_mode = CALL_AUDIO_MODE_CALL};
    cleanup_owner = owner;
    cleanup_pulse = &pulse;
    CadSourceQuery *query = g_new0(CadSourceQuery, 1);
    query->pulse = &pulse;
    pulse.source_queries = g_list_prepend(NULL, query);
    source_query_pending = TRUE;
    if (explicit_mute)
        command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    root_reply(TRUE);
    /* A late profile snapshot is the hardware baseline, not user intent. */
    mic = explicit_mute ? CALL_AUDIO_MIC_ON : CALL_AUDIO_MIC_OFF;
    cad_manager_native_changed();
    flush();
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_UNKNOWN);
    g_assert_null(native_op);
    g_assert_null(request);
    g_assert_cmpuint(replies, ==, 0);
    source_query_free(query);
    flush();
    g_assert_cmpint(cad_route_owner_get_muted(owner), ==, explicit_mute);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    assert_native(CAD_OPERATION_MUTE_MIC, explicit_mute);
    g_assert_null(request);
    g_assert_cmpuint(replies, ==, 0);
    native_reply(TRUE);
    assert_root("mute");
    g_assert_true(g_variant_lookup(request_params, "muted", "b", &requested_mute));
    g_assert_cmpint(requested_mute, ==, explicit_mute);
    g_assert_cmpuint(replies, ==, 0);
    root_reply(TRUE);
    g_assert_cmpint(mic, ==, explicit_mute ? CALL_AUDIO_MIC_OFF : CALL_AUDIO_MIC_ON);
    g_assert_cmpuint(replies, ==, explicit_mute ? 1 : 0);
    if (explicit_mute)
        g_assert_true(last_success);
    finish(owner, watch);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/owner/actual-stable-pulse-cleanup", pulse_loss_while_stable);
    g_test_add_data_func("/owner/actual-binding-query-drain", GUINT_TO_POINTER(FALSE),
                         binding_query_drain);
    g_test_add_data_func("/owner/actual-binding-query-explicit-mute", GUINT_TO_POINTER(TRUE),
                         binding_query_drain);
    return g_test_run();
}
