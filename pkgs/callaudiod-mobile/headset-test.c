/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "headset.c"

static pa_context *context = (pa_context *)0x100;
static pa_context_state_t context_state;
static int context_error;
static pa_card_info_cb_t card_cb;
static pa_source_info_cb_t source_cb;
static guint source_writes;
static gboolean source_muted;
static pa_context_success_cb_t select_cb;
static void *callback_data;
static GAsyncReadyCallback ready_cb;
static gpointer ready_data;
static GCancellable *ready_cancel;
static CadNativeReady *fake_ready;
static GAsyncResult *reply;
static guint references, writes, completions;
static char *selected_profile;

pa_context *pa_context_ref(pa_context *ctx)
{
    references++;
    return ctx;
}
void pa_context_unref(pa_context *ctx)
{
    references--;
}
pa_context_state_t pa_context_get_state(const pa_context *ctx)
{
    return context_state;
}
int pa_context_errno(const pa_context *ctx)
{
    return context_error;
}
void pa_operation_cancel(pa_operation *operation)
{
}
void pa_operation_unref(pa_operation *operation)
{
}
pa_operation *pa_context_get_card_info_list(pa_context *ctx, pa_card_info_cb_t cb, void *data)
{
    card_cb = cb;
    callback_data = data;
    return (pa_operation *)1;
}
pa_operation *pa_context_get_card_info_by_index(pa_context *ctx, uint32_t card,
                                                pa_card_info_cb_t cb, void *data)
{
    return pa_context_get_card_info_list(ctx, cb, data);
}
pa_operation *pa_context_set_card_profile_by_index(pa_context *ctx, uint32_t card,
                                                   const char *profile, pa_context_success_cb_t cb,
                                                   void *data)
{
    writes++;
    g_free(selected_profile);
    selected_profile = g_strdup(profile);
    select_cb = cb;
    callback_data = data;
    return (pa_operation *)2;
}
pa_operation *pa_context_get_source_info_by_index(pa_context *ctx, uint32_t source,
                                                  pa_source_info_cb_t cb, void *data)
{
    source_cb = cb;
    callback_data = data;
    return (pa_operation *)3;
}
pa_operation *pa_context_set_source_mute_by_index(pa_context *ctx, uint32_t source, int muted,
                                                  pa_context_success_cb_t cb, void *data)
{
    source_writes++;
    source_muted = muted;
    select_cb = cb;
    callback_data = data;
    return (pa_operation *)4;
}
void cad_native_ready_async(pa_context *ctx, guint32 card, const char *profile,
                            GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
    ready_cb = cb;
    ready_data = data;
    ready_cancel = g_object_ref(cancel);
}
CadNativeReady *cad_native_ready_finish(GAsyncResult *result, GError **error)
{
    return g_steal_pointer(&fake_ready);
}
void cad_native_ready_free(CadNativeReady *ready)
{
    if (!ready)
        return;
    pa_proplist_free(ready->source_properties);
    pa_proplist_free(ready->sink_properties);
    g_free(ready);
}

static pa_card_profile_info2 media = {
    .name = "a2dp-sink", .n_sinks = 1, .available = 1, .priority = 1000};
static pa_card_profile_info2 narrow = {
    .name = "headset-head-unit-msbc", .n_sinks = 1, .n_sources = 1, .available = 1, .priority = 10};
static pa_card_profile_info2 wide = {.name = "headset-head-unit-lc3-swb",
                                     .n_sinks = 1,
                                     .n_sources = 1,
                                     .available = 1,
                                     .priority = 20};
static pa_card_profile_info2 *profiles[] = {&media, &narrow, &wide};
static pa_card_info card;

static void iterate(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
}
static void completed(GObject *object, GAsyncResult *result, gpointer data)
{
    g_assert_null(reply);
    reply = g_object_ref(result);
    completions++;
}
static void reset(void)
{
    g_assert_cmpuint(references, ==, 0);
    g_assert_null(ready_cancel);
    g_assert_null(reply);
    writes = completions = source_writes = 0;
    source_cb = NULL;
    card_cb = NULL;
    select_cb = NULL;
    ready_cb = NULL;
    context_state = PA_CONTEXT_READY;
    context_error = PA_OK;
    card = (pa_card_info){
        .index = 3,
        .name = "bluez_card.test",
        .active_profile2 = &media,
        .n_profiles = G_N_ELEMENTS(profiles),
        .profiles2 = profiles,
        .proplist = pa_proplist_new(),
    };
    pa_proplist_sets(card.proplist, "device.api", "bluez5");
    pa_proplist_sets(card.proplist, "object.serial", "1001");
}
static void clean(void)
{
    g_clear_object(&reply);
    iterate();
    g_assert_cmpuint(references, ==, 0);
    g_assert_cmpuint(completions, ==, 1);
    g_clear_pointer(&selected_profile, g_free);
    pa_proplist_free(card.proplist);
}
static void deliver_card(void)
{
    card_cb(context, &card, 0, callback_data);
    /* Error completes and cancels the Pulse operation, so no end callback. */
    if (!((HeadsetTask *)g_task_get_task_data(G_TASK(callback_data)))->finished)
        card_cb(context, NULL, 1, callback_data);
    iterate();
}
static void endpoints(void)
{
    fake_ready = g_new0(CadNativeReady, 1);
    fake_ready->source_properties = pa_proplist_new();
    fake_ready->sink_properties = pa_proplist_new();
    pa_proplist_sets(fake_ready->source_properties, "object.serial", "201");
    pa_proplist_sets(fake_ready->sink_properties, "object.serial", "202");
    pa_proplist_sets(fake_ready->source_properties, "device.id", "7");
    pa_proplist_sets(fake_ready->sink_properties, "device.id", "7");
    pa_proplist_sets(fake_ready->sink_properties, "device.api", "bluez5");
}
static void deliver_endpoints(void)
{
    ready_cb(NULL, NULL, ready_data);
    g_clear_object(&ready_cancel);
    iterate();
}

static void test_list(void)
{
    GPtrArray *cards;
    reset();
    cad_headset_list_async(context, NULL, completed, NULL);
    card_cb(context, &card, 0, callback_data);
    pa_proplist_sets(card.proplist, "device.api", "alsa");
    card_cb(context, &card, 0, callback_data);
    pa_proplist_sets(card.proplist, "device.api", "bluez5");
    card.n_profiles = 1; /* Connected media-only device has no call capability. */
    card_cb(context, &card, 0, callback_data);
    card_cb(context, NULL, 1, callback_data);
    iterate();
    cards = cad_headset_list_finish(reply, NULL);
    g_assert_cmpuint(cards->len, ==, 1);
    g_assert_cmpstr(((CadHeadset *)cards->pdata[0])->profile, ==, wide.name);
    g_assert_cmpuint(writes, ==, 0);
    g_ptr_array_unref(cards);
    clean();
}

static void test_prepare(gconstpointer data)
{
    guint scenario = GPOINTER_TO_UINT(data);
    CadHeadset *headset;
    CadHeadsetLease *lease;
    CadNativeReady *result;
    reset();
    if (scenario == 1)
        card.active_profile2 = &wide; /* Already negotiated: avoid profile write. */
    headset = snapshot(&card);
    lease = cad_headset_lease_new(context, headset);
    cad_headset_prepare_async(lease, NULL, completed, NULL);
    deliver_card();
    g_assert_null(reply);
    g_assert_cmpuint(writes, ==, scenario == 1 ? 0 : 1);
    if (writes) {
        g_assert_cmpstr(selected_profile, ==, wide.name);
        select_cb(context, 1, callback_data);
    }
    g_assert_nonnull(ready_cb);
    iterate();
    g_assert_null(reply); /* Profile ACK is not endpoint readiness. */
    endpoints();
    if (scenario == 2)
        pa_proplist_sets(fake_ready->source_properties, "device.id", "8");
    if (scenario == 3)
        pa_proplist_unset(fake_ready->sink_properties, "object.serial");
    deliver_endpoints();
    if (scenario < 2 || scenario == 4) {
        g_assert_null(reply); /* Recheck card identity after endpoints. */
        card.active_profile2 = &wide;
        if (scenario == 4)
            pa_proplist_sets(card.proplist, "object.serial", "1002");
        deliver_card();
    }
    g_assert_nonnull(reply);
    result = cad_headset_prepare_finish(reply, NULL);
    g_assert_cmpint(result != NULL, ==, scenario < 2);
    cad_native_ready_free(result);
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

static void test_stale(gconstpointer data)
{
    CadHeadset *headset;
    CadHeadsetLease *lease;
    reset();
    headset = snapshot(&card);
    lease = cad_headset_lease_new(context, headset);
    cad_headset_prepare_async(lease, NULL, completed, NULL);
    guint scenario = GPOINTER_TO_UINT(data);
    if (scenario >= 2) {
        context_error = scenario == 2 ? PA_ERR_NOENTITY : PA_ERR_INTERNAL;
        card_cb(context, NULL, -1, callback_data);
        iterate();
    } else {
        if (scenario == 1)
            card.active_profile2 = &narrow;
        else
            pa_proplist_sets(card.proplist, "object.serial", "1002");
        deliver_card();
    }
    g_autoptr(GError) error = NULL;
    g_assert_null(cad_headset_prepare_finish(reply, &error));
    if (scenario == 1)
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_BUSY);
    else if (scenario == 3)
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_FAILED);
    else
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
    g_assert_cmpuint(writes, ==, 0);
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

static void test_restore(gconstpointer data)
{
    guint scenario = GPOINTER_TO_UINT(data);
    CadHeadset *headset;
    CadHeadsetLease *lease;
    reset();
    headset = snapshot(&card);
    lease = cad_headset_lease_new(context, headset);
    lease->profile_phase = APPLIED; /* A completed preparation owns this profile. */
    card.active_profile2 = scenario == 1 ? &narrow : scenario == 2 ? &media : &wide;
    cad_headset_restore_async(lease, NULL, completed, NULL);
    deliver_card();
    if (scenario == 0 || scenario == 3) {
        g_assert_cmpstr(selected_profile, ==, media.name);
        select_cb(context, 1, callback_data);
        g_assert_null(reply);
        if (scenario == 3) {
            deliver_card(); /* Profile publication lags its acknowledgement. */
            g_assert_null(reply);
            tick(callback_data);
        }
        card.active_profile2 = &media;
        deliver_card();
        g_assert_cmpuint(writes, ==, 1);
    } else {
        g_assert_cmpuint(writes, ==, 0);
    }
    g_assert_cmpint(cad_headset_restore_finish(reply, NULL), ==, scenario != 1);
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

static void test_profile_write_failure(gconstpointer data)
{
    gboolean missing = GPOINTER_TO_INT(data);
    g_autoptr(GError) error = NULL;
    reset();
    CadHeadset *headset = snapshot(&card);
    CadHeadsetLease *lease = cad_headset_lease_new(context, headset);
    cad_headset_prepare_async(lease, NULL, completed, NULL);
    deliver_card();
    g_assert_cmpuint(writes, ==, 1);
    context_error = missing ? PA_ERR_NOENTITY : PA_ERR_INTERNAL;
    select_cb(context, 0, callback_data);
    iterate();
    g_assert_null(cad_headset_prepare_finish(reply, &error));
    if (missing)
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
    else
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_FAILED);
    g_assert_null(ready_cb);
    g_assert_cmpint(lease->profile_phase, ==, UNCERTAIN);
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

static void test_pending_write(void)
{
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    CadHeadset *headset;
    CadHeadsetLease *lease;
    reset();
    headset = snapshot(&card);
    lease = cad_headset_lease_new(context, headset);
    cad_headset_prepare_async(lease, cancel, completed, NULL);
    deliver_card(); /* Submitted, but the server has not acknowledged it. */
    g_assert_cmpuint(writes, ==, 1);
    g_cancellable_cancel(cancel);
    tick(callback_data);
    iterate();
    g_assert_null(cad_headset_prepare_finish(reply, NULL));
    g_clear_object(&reply);
    completions = 0;
    /* Merely seeing the original profile is not a restoration receipt: the
     * cancelled command may still execute later on the same server. */
    g_assert_cmpint(lease->profile_phase, ==, UNCERTAIN);
    cad_headset_restore_async(lease, NULL, completed, NULL);
    iterate();
    g_assert_nonnull(reply);
    g_assert_false(cad_headset_restore_finish(reply, NULL));
    g_assert_cmpuint(writes, ==, 1);
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

static void test_overlapping_requests(void)
{
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    CadHeadset *headset;
    CadHeadsetLease *lease;
    gpointer pending;
    reset();
    headset = snapshot(&card);
    lease = cad_headset_lease_new(context, headset);
    cad_headset_prepare_async(lease, cancel, completed, NULL);
    pending = callback_data;
    cad_headset_restore_async(lease, NULL, completed, NULL);
    iterate();
    g_assert_false(cad_headset_restore_finish(reply, NULL));
    g_assert_true(lease->busy);
    g_clear_object(&reply);
    completions = 0;
    g_cancellable_cancel(cancel);
    tick(pending);
    iterate();
    g_assert_null(cad_headset_prepare_finish(reply, NULL));
    g_assert_false(lease->busy);
    g_assert_cmpint(lease->profile_phase, ==, ORIGINAL);
    g_assert_cmpuint(writes, ==, 0);
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

static void test_cancel_after_ack(gconstpointer data)
{
    gboolean timeout = GPOINTER_TO_INT(data);
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    CadHeadset *headset;
    CadHeadsetLease *lease;
    reset();
    headset = snapshot(&card);
    lease = cad_headset_lease_new(context, headset);
    cad_headset_prepare_async(lease, cancel, completed, NULL);
    deliver_card();
    select_cb(context, 1, callback_data);
    g_cancellable_cancel(cancel);
    tick(ready_data);
    deliver_endpoints();
    g_assert_null(cad_headset_prepare_finish(reply, NULL));
    g_assert_cmpint(lease->profile_phase, ==, APPLY_ACKED);
    g_clear_object(&reply);
    completions = 0;
    cad_headset_restore_async(lease, NULL, completed, NULL);
    deliver_card(); /* Still publishes the pre-PREPARE media profile. */
    g_assert_null(reply);
    g_assert_cmpuint(writes, ==, 1);
    if (timeout) {
        ((HeadsetTask *)g_task_get_task_data(G_TASK(callback_data)))->deadline = 0;
        tick(callback_data);
        iterate();
        g_assert_false(cad_headset_restore_finish(reply, NULL));
        g_assert_cmpint(lease->profile_phase, ==, APPLY_ACKED);
    } else {
        /* Only once the application is observed may restoration proceed. */
        card.active_profile2 = &wide;
        tick(callback_data);
        deliver_card();
        g_assert_cmpuint(writes, ==, 2);
        g_assert_cmpstr(selected_profile, ==, media.name);
        select_cb(context, 1, callback_data);
        card.active_profile2 = &media;
        deliver_card();
        g_assert_true(cad_headset_restore_finish(reply, NULL));
        g_assert_cmpint(lease->profile_phase, ==, ORIGINAL);
    }
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

static void test_unowned_restore(void)
{
    CadHeadset *headset;
    CadHeadsetLease *lease;
    reset();
    headset = snapshot(&card);
    lease = cad_headset_lease_new(context, headset);
    card.active_profile2 = &wide; /* Changed outside this unused lease. */
    cad_headset_restore_async(lease, NULL, completed, NULL);
    deliver_card();
    g_assert_false(cad_headset_restore_finish(reply, NULL));
    g_assert_cmpuint(writes, ==, 0);
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

static void test_cancel(gconstpointer data)
{
    guint scenario = GPOINTER_TO_UINT(data);
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    CadHeadset *headset;
    CadHeadsetLease *lease;
    reset();
    headset = snapshot(&card);
    lease = cad_headset_lease_new(context, headset);
    if (scenario == 0)
        g_cancellable_cancel(cancel);
    cad_headset_prepare_async(lease, cancel, completed, NULL);
    if (scenario != 0) {
        deliver_card();
        select_cb(context, 1, callback_data);
        g_assert_nonnull(ready_cancel);
        if (scenario == 1)
            g_cancellable_cancel(cancel);
        else if (scenario == 2)
            context_state = PA_CONTEXT_FAILED;
        else
            ((HeadsetTask *)g_task_get_task_data(G_TASK(ready_data)))->deadline = 0;
        tick(ready_data);
        g_assert_true(g_cancellable_is_cancelled(ready_cancel));
        endpoints(); /* An already queued late reply must not publish success. */
        deliver_endpoints();
    }
    iterate();
    g_assert_null(cad_headset_prepare_finish(reply, NULL));
    if (scenario == 0)
        g_assert_cmpuint(writes, ==, 0);
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

static void test_source_mute(gconstpointer data)
{
    guint scenario = GPOINTER_TO_UINT(data);
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    reset();
    CadHeadset *headset = snapshot(&card);
    CadHeadsetLease *lease = cad_headset_lease_new(context, headset);
    lease->profile_phase = APPLIED;
    endpoints();
    CadNativeReady *ready = g_steal_pointer(&fake_ready);
    ready->source = 20;
    pa_source_info source = {.index = 20, .card = card.index, .proplist = ready->source_properties};
    cad_headset_mute_async(lease, ready, TRUE, cancel, completed, NULL);
    if (scenario == 1)
        pa_proplist_sets(source.proplist, "object.serial", "299");
    if (scenario == 2)
        source.card++;
    if (scenario == 3)
        g_cancellable_cancel(cancel);
    if (scenario == 4 || scenario == 5) {
        context_error = scenario == 4 ? PA_ERR_NOENTITY : PA_ERR_INTERNAL;
        source_cb(context, NULL, -1, callback_data);
    } else {
        source_cb(context, &source, 0, callback_data);
        if (!((HeadsetTask *)g_task_get_task_data(G_TASK(callback_data)))->finished) {
            source_cb(context, NULL, 1, callback_data);
            g_assert_cmpuint(source_writes, ==, 1);
            g_assert_true(source_muted);
            context_error = scenario == 6 ? PA_ERR_NOENTITY : PA_ERR_INTERNAL;
            select_cb(context, scenario == 0, callback_data);
        }
    }
    iterate();
    g_autoptr(GError) error = NULL;
    g_assert_cmpint(cad_headset_mute_finish(reply, &error), ==, scenario == 0);
    if (scenario == 0)
        g_assert_no_error(error);
    else if (scenario == 3)
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    else if (scenario == 5 || scenario == 7)
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_FAILED);
    else
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
    g_assert_cmpuint(source_writes, ==, (scenario == 0 || scenario >= 6) ? 1 : 0);
    g_assert_cmpuint(writes, ==, 0);
    g_assert_false(cad_headset_lease_has_pending_profile(lease));
    cad_native_ready_free(ready);
    cad_headset_free(headset);
    cad_headset_lease_unref(lease);
    clean();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_data_func("/headset/source-mute", GUINT_TO_POINTER(0), test_source_mute);
    g_test_add_data_func("/headset/replaced-source", GUINT_TO_POINTER(1), test_source_mute);
    g_test_add_data_func("/headset/wrong-source-card", GUINT_TO_POINTER(2), test_source_mute);
    g_test_add_data_func("/headset/cancel-source-mute", GUINT_TO_POINTER(3), test_source_mute);
    g_test_add_data_func("/headset/missing-source", GUINT_TO_POINTER(4), test_source_mute);
    g_test_add_data_func("/headset/source-query-error", GUINT_TO_POINTER(5), test_source_mute);
    g_test_add_data_func("/headset/source-lost-at-write", GUINT_TO_POINTER(6), test_source_mute);
    g_test_add_data_func("/headset/source-write-error", GUINT_TO_POINTER(7), test_source_mute);
    g_test_add_func("/headset/discovery", test_list);
    g_test_add_data_func("/headset/prepare", GUINT_TO_POINTER(0), test_prepare);
    g_test_add_data_func("/headset/already-selected", GUINT_TO_POINTER(1), test_prepare);
    g_test_add_data_func("/headset/mixed-devices", GUINT_TO_POINTER(2), test_prepare);
    g_test_add_data_func("/headset/missing-serial", GUINT_TO_POINTER(3), test_prepare);
    g_test_add_data_func("/headset/replaced-after-endpoints", GUINT_TO_POINTER(4), test_prepare);
    g_test_add_data_func("/headset/replaced-card", GUINT_TO_POINTER(0), test_stale);
    g_test_add_data_func("/headset/changed-profile", GUINT_TO_POINTER(1), test_stale);
    g_test_add_data_func("/headset/missing-card", GUINT_TO_POINTER(2), test_stale);
    g_test_add_data_func("/headset/card-query-error", GUINT_TO_POINTER(3), test_stale);
    g_test_add_data_func("/headset/restore", GUINT_TO_POINTER(0), test_restore);
    g_test_add_data_func("/headset/preserve-new-profile", GUINT_TO_POINTER(1), test_restore);
    g_test_add_data_func("/headset/already-restored", GUINT_TO_POINTER(2), test_restore);
    g_test_add_data_func("/headset/delayed-restore", GUINT_TO_POINTER(3), test_restore);
    g_test_add_data_func("/headset/card-lost-at-write", GINT_TO_POINTER(TRUE),
                         test_profile_write_failure);
    g_test_add_data_func("/headset/profile-write-error", GINT_TO_POINTER(FALSE),
                         test_profile_write_failure);
    g_test_add_func("/headset/pending-write-cancel", test_pending_write);
    g_test_add_func("/headset/overlapping-requests", test_overlapping_requests);
    g_test_add_data_func("/headset/cancel-after-ack", GINT_TO_POINTER(0), test_cancel_after_ack);
    g_test_add_data_func("/headset/unobserved-application-timeout", GINT_TO_POINTER(1),
                         test_cancel_after_ack);
    g_test_add_func("/headset/unowned-restore", test_unowned_restore);
    g_test_add_data_func("/headset/cancel-before-write", GUINT_TO_POINTER(0), test_cancel);
    g_test_add_data_func("/headset/cancel-during-observation", GUINT_TO_POINTER(1), test_cancel);
    g_test_add_data_func("/headset/server-loss", GUINT_TO_POINTER(2), test_cancel);
    g_test_add_data_func("/headset/timeout", GUINT_TO_POINTER(3), test_cancel);
    return g_test_run();
}
