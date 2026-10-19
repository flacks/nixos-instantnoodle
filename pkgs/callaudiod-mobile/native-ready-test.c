/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <gio/gio.h>
#include <pulse/pulseaudio.h>

/* The real readiness implementation, with asynchronous Pulse replies below. */
#include "native-ready.c"

static pa_card_info_cb_t card_cb;
static pa_sink_info_cb_t sink_cb;
static pa_source_info_cb_t source_cb;
static void *callback_data;
static gboolean done, accepted;
static CadNativeReady *result;
static GError *failure;
static unsigned refs;
static pa_context *context = (pa_context *)0x100;
static pa_context_state_t context_state = PA_CONTEXT_READY;

pa_context *pa_context_ref(pa_context *ctx)
{
    refs++;
    return ctx;
}
void pa_context_unref(pa_context *ctx)
{
    refs--;
}
pa_context_state_t pa_context_get_state(const pa_context *ctx)
{
    return context_state;
}
void pa_operation_cancel(pa_operation *op)
{
}
void pa_operation_unref(pa_operation *op)
{
}
pa_operation *pa_context_get_card_info_by_index(pa_context *ctx, uint32_t card,
                                                pa_card_info_cb_t cb, void *data)
{
    card_cb = cb;
    callback_data = data;
    return (pa_operation *)1;
}
pa_operation *pa_context_get_sink_info_list(pa_context *ctx, pa_sink_info_cb_t cb, void *data)
{
    sink_cb = cb;
    callback_data = data;
    return (pa_operation *)1;
}
pa_operation *pa_context_get_source_info_list(pa_context *ctx, pa_source_info_cb_t cb, void *data)
{
    source_cb = cb;
    callback_data = data;
    return (pa_operation *)1;
}

static void completed(GObject *object, GAsyncResult *task, gpointer data)
{
    result = cad_native_ready_finish(task, &failure);
    accepted = result != NULL;
    done = TRUE;
}

static void iterate(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static void test_ready_after_source(gconstpointer data)
{
    gboolean mode = GPOINTER_TO_INT(data);
    done = accepted = FALSE;
    result = NULL;
    card_cb = NULL;
    sink_cb = NULL;
    source_cb = NULL;
    pa_card_profile_info2 profile = {
        .name = "Voice Call (Earpiece, Mic2)", .n_sinks = 1, .n_sources = 1};
    pa_card_profile_info2 *profiles[] = {&profile};
    pa_card_port_info out = {.name = "Earpiece",
                             .direction = PA_DIRECTION_OUTPUT,
                             .n_profiles = 1,
                             .profiles2 = profiles};
    pa_card_port_info in = {
        .name = "Mic2", .direction = PA_DIRECTION_INPUT, .n_profiles = 1, .profiles2 = profiles};
    pa_card_port_info *ports[] = {&out, &in};
    pa_card_info card = {.index = 3, .active_profile2 = &profile, .n_ports = 2, .ports = ports};
    pa_sink_port_info sink_port = {.name = "Earpiece"};
    pa_source_port_info source_port = {.name = "Mic2"};
    pa_sink_info sink = {.index = 7, .card = 3, .name = "receiver", .active_port = &sink_port};
    pa_source_info source = {.index = 8,
                             .card = 3,
                             .name = "mic",
                             .active_port = &source_port,
                             .monitor_of_sink = PA_INVALID_INDEX};

    sink.proplist = pa_proplist_new();
    source.proplist = pa_proplist_new();
    pa_proplist_sets(sink.proplist, "object.serial", "1001");
    pa_proplist_sets(source.proplist, "object.serial", "1002");

    if (mode) {
        /* CALL still pending when a concurrent Speaker request selects this. */
        profile.name = "Voice Call (Mic2, Speaker2)";
        cad_native_ready_mode_async(context, 3, "Voice Call", NULL, completed, NULL);
    } else {
        cad_native_ready_async(context, 3, profile.name, NULL, completed, NULL);
    }
    g_assert_nonnull(card_cb);
    card_cb(context, &card, 0, callback_data);
    card_cb(context, NULL, 1, callback_data);
    g_assert_nonnull(sink_cb);
    sink_cb(context, &sink, 0, callback_data);
    sink_cb(context, NULL, 1, callback_data);
    iterate();
    g_assert_false(done);
    g_assert_nonnull(source_cb);
    source_cb(context, &source, 0, callback_data);
    source_cb(context, NULL, 1, callback_data);
    g_assert_false(done); /* Recheck the card before acknowledging its endpoints. */
    if (mode) {
        /* Another route changed inside the mode while endpoints were read.
         * Restart the entire observation, never combine two profiles' ports.
         */
        profile.name = "Voice Call (Earpiece, Mic2)";
        card_cb(context, &card, 0, callback_data);
        card_cb(context, NULL, 1, callback_data);
        iterate();
        g_assert_false(done);
        tick(callback_data);
        card_cb(context, &card, 0, callback_data);
        card_cb(context, NULL, 1, callback_data);
        sink_cb(context, &sink, 0, callback_data);
        sink_cb(context, NULL, 1, callback_data);
        source_cb(context, &source, 0, callback_data);
        source_cb(context, NULL, 1, callback_data);
        g_assert_false(done);
    }
    card_cb(context, &card, 0, callback_data);
    card_cb(context, NULL, 1, callback_data);
    iterate();
    g_assert_true(done);
    g_assert_true(accepted);
    g_assert_no_error(failure);
    g_assert_cmpuint(result->source, ==, 8);
    g_assert_cmpuint(result->sink, ==, 7);
    /* Pulse reply storage is transient; retained endpoint metadata must own
     * its strings after the source callbacks have returned. */
    pa_proplist_sets(sink.proplist, "object.serial", "2001");
    pa_proplist_sets(source.proplist, "object.serial", "2002");
    g_assert_cmpstr(pa_proplist_gets(result->sink_properties, "object.serial"), ==, "1001");
    g_assert_cmpstr(pa_proplist_gets(result->source_properties, "object.serial"), ==, "1002");
    pa_proplist_free(sink.proplist);
    pa_proplist_free(source.proplist);
    cad_native_ready_free(result);
    g_assert_cmpuint(refs, ==, 0);
}

static void test_abandon_observation(gconstpointer data)
{
    int expected = GPOINTER_TO_INT(data);
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    done = accepted = FALSE;
    result = NULL;
    cad_native_ready_async(context, 3, "Voice Call", cancel, completed, NULL);
    ReadyState *state = g_task_get_task_data(G_TASK(callback_data));
    if (expected == G_IO_ERROR_CANCELLED)
        g_cancellable_cancel(cancel);
    else if (expected == G_IO_ERROR_CONNECTION_CLOSED)
        context_state = PA_CONTEXT_FAILED;
    else
        state->deadline = 0;
    tick(callback_data);
    iterate();
    g_assert_true(done);
    g_assert_false(accepted);
    g_assert_error(failure, G_IO_ERROR, expected);
    g_clear_error(&failure);
    context_state = PA_CONTEXT_READY;
    g_assert_cmpuint(refs, ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_data_func("/native-ready/wait-for-source", GINT_TO_POINTER(FALSE),
                         test_ready_after_source);
    g_test_add_data_func("/native-ready/overlapping-mode-and-speaker", GINT_TO_POINTER(TRUE),
                         test_ready_after_source);
    g_test_add_data_func("/native-ready/cancel", GINT_TO_POINTER(G_IO_ERROR_CANCELLED),
                         test_abandon_observation);
    g_test_add_data_func("/native-ready/server-loss", GINT_TO_POINTER(G_IO_ERROR_CONNECTION_CLOSED),
                         test_abandon_observation);
    g_test_add_data_func("/native-ready/deadline", GINT_TO_POINTER(G_IO_ERROR_TIMED_OUT),
                         test_abandon_observation);
    return g_test_run();
}
