/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "media-policy.c"

static pa_context *context = (pa_context *)0x100;
static pa_context_state_t context_state = PA_CONTEXT_READY;
static pa_server_info_cb_t server_cb;
static pa_sink_info_cb_t sink_cb;
static pa_source_info_cb_t source_cb;
static pa_card_info_cb_t card_cb;
static pa_context_success_cb_t success_cb;
static gpointer callback_data;
static guint references, volume_writes, default_writes;
static pa_cvolume written_volume;
static GAsyncResult *reply;
static char *written_sink, *written_source;

pa_context *pa_context_ref(pa_context *ctx)
{
    ++references;
    return ctx;
}
void pa_context_unref(pa_context *ctx) { --references; }
pa_context_state_t pa_context_get_state(const pa_context *ctx) { return context_state; }
void pa_operation_cancel(pa_operation *op) {}
void pa_operation_unref(pa_operation *op) {}
pa_operation *pa_context_get_server_info(pa_context *ctx, pa_server_info_cb_t cb, void *data)
{
    server_cb = cb;
    callback_data = data;
    return (pa_operation *)1;
}
pa_operation *pa_context_get_sink_info_by_name(pa_context *ctx, const char *name,
                                               pa_sink_info_cb_t cb, void *data)
{
    sink_cb = cb;
    callback_data = data;
    return (pa_operation *)2;
}
pa_operation *pa_context_get_sink_info_by_index(pa_context *ctx, uint32_t index,
                                                pa_sink_info_cb_t cb, void *data)
{
    return pa_context_get_sink_info_by_name(ctx, "sink", cb, data);
}
pa_operation *pa_context_get_source_info_by_index(pa_context *ctx, uint32_t index,
                                                  pa_source_info_cb_t cb, void *data)
{
    source_cb = cb;
    callback_data = data;
    return (pa_operation *)3;
}
pa_operation *pa_context_get_card_info_by_index(pa_context *ctx, uint32_t index,
                                                pa_card_info_cb_t cb, void *data)
{
    card_cb = cb;
    callback_data = data;
    return (pa_operation *)4;
}
pa_operation *pa_context_set_sink_volume_by_index(pa_context *ctx, uint32_t index,
                                                  const pa_cvolume *volume,
                                                  pa_context_success_cb_t cb, void *data)
{
    ++volume_writes;
    written_volume = *volume;
    success_cb = cb;
    callback_data = data;
    return (pa_operation *)5;
}
pa_operation *pa_context_set_default_sink(pa_context *ctx, const char *name,
                                          pa_context_success_cb_t cb, void *data)
{
    ++default_writes;
    g_free(written_sink);
    written_sink = g_strdup(name);
    success_cb = cb;
    callback_data = data;
    return (pa_operation *)6;
}
pa_operation *pa_context_set_default_source(pa_context *ctx, const char *name,
                                            pa_context_success_cb_t cb, void *data)
{
    ++default_writes;
    g_free(written_source);
    written_source = g_strdup(name);
    success_cb = cb;
    callback_data = data;
    return (pa_operation *)7;
}

static void flush(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
}
static void completed(GObject *object, GAsyncResult *result, gpointer data)
{
    g_assert_null(reply);
    reply = g_object_ref(result);
}
static pa_sink_info sink = {.index = 20, .card = 7, .name = "media-sink"};
static pa_card_info card = {.index = 7, .name = "bluez-card"};
static pa_source_info source = {
    .index = 21, .card = 7, .name = "headset-source", .monitor_of_sink = PA_INVALID_INDEX};
static pa_server_info server = {.default_sink_name = "media-sink",
                                .default_source_name = "previous-source"};
static CadMediaPolicy *start_with_preferences(gboolean reset)
{
    g_assert_cmpuint(references, ==, 0);
    g_assert_null(reply);
    context_state = PA_CONTEXT_READY;
    volume_writes = default_writes = 0;
    pa_cvolume_set(&sink.volume, 2, PA_VOLUME_NORM * 3 / 4);
    card.proplist = pa_proplist_new();
    pa_proplist_sets(card.proplist, "object.serial", "700");
    g_autoptr(GSettings) preferences = g_settings_new("org.mobian-project.CallAudio");
    if (reset)
        g_settings_reset(preferences, "call-volume");
    CadMediaPolicy *policy = cad_media_policy_new(context);
    server_cb(context, &server, callback_data);
    sink_cb(context, &sink, 0, callback_data);
    card_cb(context, &card, 0, callback_data);
    flush();
    g_assert_cmpuint(cad_media_policy_get_card(policy), ==, 7);
    g_assert_cmpuint(volume_writes + default_writes, ==, 0);
    return policy;
}
static CadMediaPolicy *start(void) { return start_with_preferences(TRUE); }
static void finish_policy(CadMediaPolicy *policy)
{
    /* Cancel the outstanding observer before releasing this connection. */
    context_state = PA_CONTEXT_FAILED;
    g_object_unref(policy);
    g_clear_object(&reply);
    for (guint i = 0; i < 100 && references; ++i) {
        g_usleep(1000);
        flush();
    }
    g_assert_cmpuint(references, ==, 0);
    pa_proplist_free(card.proplist);
    g_clear_pointer(&written_sink, g_free);
    g_clear_pointer(&written_source, g_free);
}
static void begin(CadMediaPolicy *policy)
{
    guint before = default_writes;
    cad_media_policy_begin(policy);
    sink_cb(context, &sink, 0, callback_data);
    card_cb(context, &card, 0, callback_data);
    g_assert_cmpuint(pa_cvolume_max(&written_volume), ==, PA_VOLUME_NORM / 4);
    success_cb(context, 1, callback_data);
    flush();
    g_assert_cmpuint(default_writes, ==, before);
}
static void route(CadMediaPolicy *policy, gboolean expect_success)
{
    cad_media_policy_route_async(policy, 20, 21, completed, NULL);
    sink_cb(context, &sink, 0, callback_data);
    card_cb(context, &card, 0, callback_data);
    source_cb(context, &source, 0, callback_data);
    if (expect_success) {
        success_cb(context, 1, callback_data);
        success_cb(context, 1, callback_data);
        success_cb(context, 1, callback_data);
    }
    flush();
    g_assert_nonnull(reply);
    g_assert_cmpint(cad_media_policy_route_finish(policy, reply, NULL), ==, expect_success);
    g_clear_object(&reply);
}
static void test_lifecycle(void)
{
    CadMediaPolicy *policy = start();
    begin(policy);
    sink.name = "headset-sink";
    route(policy, TRUE);
    g_assert_cmpstr(written_sink, ==, "headset-sink");
    g_assert_cmpstr(written_source, ==, "headset-source");
    g_assert_cmpuint(pa_cvolume_max(&written_volume), ==, PA_VOLUME_NORM / 4);

    /* A stable GNOME volume change survives the following call-route change. */
    server.default_sink_name = "headset-sink";
    cad_media_policy_refresh(policy);
    server_cb(context, &server, callback_data);
    pa_cvolume_set(&sink.volume, 2, PA_VOLUME_NORM / 2);
    sink_cb(context, &sink, 0, callback_data);
    card_cb(context, &card, 0, callback_data);
    flush();
    route(policy, TRUE);
    g_assert_cmpuint(pa_cvolume_max(&written_volume), ==, PA_VOLUME_NORM / 2);

    sink.name = "media-sink";
    cad_media_policy_end_async(policy, completed, NULL);
    sink_cb(context, &sink, 0, callback_data);
    card_cb(context, &card, 0, callback_data);
    g_assert_cmpuint(pa_cvolume_max(&written_volume), ==, PA_VOLUME_NORM * 3 / 4);
    success_cb(context, 1, callback_data);
    success_cb(context, 1, callback_data);
    success_cb(context, 1, callback_data);
    flush();
    g_assert_true(cad_media_policy_route_finish(policy, reply, NULL));
    g_assert_cmpstr(written_sink, ==, "media-sink");
    g_assert_cmpstr(written_source, ==, "previous-source");
    g_clear_object(&reply);
    /* Call volume is independent of restored media volume and survives hangup. */
    begin(policy);
    route(policy, TRUE);
    g_assert_cmpuint(pa_cvolume_max(&written_volume), ==, PA_VOLUME_NORM / 2);
    finish_policy(policy);
    server.default_sink_name = "media-sink";
}
static void test_wrong_source(void)
{
    CadMediaPolicy *policy = start();
    begin(policy);
    guint before = volume_writes + default_writes;
    source.card = 8;
    route(policy, FALSE);
    g_assert_cmpuint(volume_writes + default_writes, ==, before);
    source.card = 7;
    finish_policy(policy);
}
static void test_card_reuse(void)
{
    CadMediaPolicy *policy = start();
    begin(policy);
    guint before = volume_writes + default_writes;
    cad_media_policy_end_async(policy, completed, NULL);
    sink_cb(context, &sink, 0, callback_data);
    pa_proplist_sets(card.proplist, "object.serial", "701");
    card_cb(context, &card, 0, callback_data);
    flush();
    g_assert_false(cad_media_policy_route_finish(policy, reply, NULL));
    g_assert_cmpuint(volume_writes + default_writes, ==, before);
    finish_policy(policy);
}
static void test_stale_observer(void)
{
    CadMediaPolicy *policy = start();
    cad_media_policy_refresh(policy);
    GTask *old = g_object_ref(callback_data);
    cad_media_policy_begin(policy);
    server_cb(context, &server, old);
    g_assert_cmpuint(cad_media_policy_get_card(policy), ==, 7);
    g_object_unref(old);
    finish_policy(policy);
}
static void test_call_before_discovery(void)
{
    CadMediaPolicy *policy = start();
    device_clear(&policy->current); /* A fresh audio-server connection. */
    cad_media_policy_begin(policy);
    g_assert_cmpuint(policy->call_volume, ==, PA_VOLUME_NORM / 4);
    g_assert_cmpuint(cad_media_policy_get_card(policy), ==, PA_INVALID_INDEX);
    server_cb(context, &server, callback_data);
    sink_cb(context, &sink, 0, callback_data);
    card_cb(context, &card, 0, callback_data);
    g_assert_cmpuint(cad_media_policy_get_card(policy), ==, 7);
    sink_cb(context, &sink, 0, callback_data);
    card_cb(context, &card, 0, callback_data);
    g_assert_cmpuint(pa_cvolume_max(&written_volume), ==, PA_VOLUME_NORM / 4);
    success_cb(context, 1, callback_data);
    flush();
    g_assert_cmpuint(pa_cvolume_max(&policy->saved.volume), ==, PA_VOLUME_NORM * 3 / 4);
    finish_policy(policy);
}
static void test_remembered_volume_after_reconnect(void)
{
    CadMediaPolicy *policy = start();
    g_autoptr(GSettings) preferences = g_settings_new("org.mobian-project.CallAudio");

    /* A configured initial preference is used for call audio, not ringing. */
    g_settings_set_uint(preferences, "call-volume", PA_VOLUME_NORM / 2);
    begin(policy);
    route(policy, TRUE);
    g_assert_cmpuint(pa_cvolume_max(&written_volume), ==, PA_VOLUME_NORM / 2);

    cad_media_policy_refresh(policy);
    server_cb(context, &server, callback_data);
    pa_cvolume_set(&sink.volume, 2, PA_VOLUME_NORM * 3 / 8);
    sink_cb(context, &sink, 0, callback_data);
    card_cb(context, &card, 0, callback_data);
    flush();
    g_assert_cmpuint(g_settings_get_uint(preferences, "call-volume"), ==, PA_VOLUME_NORM * 3 / 8);
    finish_policy(policy);

    /* An audio-provider replacement constructs a fresh policy object. */
    policy = start_with_preferences(FALSE);
    begin(policy);
    route(policy, TRUE);
    g_assert_cmpuint(pa_cvolume_max(&written_volume), ==, PA_VOLUME_NORM * 3 / 8);
    finish_policy(policy);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/media/lifecycle-and-volume", test_lifecycle);
    g_test_add_func("/media/wrong-source-card", test_wrong_source);
    g_test_add_func("/media/card-index-reuse", test_card_reuse);
    g_test_add_func("/media/stale-observer", test_stale_observer);
    g_test_add_func("/media/call-before-discovery", test_call_before_discovery);
    g_test_add_func("/media/remembered-volume-after-reconnect",
                    test_remembered_volume_after_reconnect);
    return g_test_run();
}
