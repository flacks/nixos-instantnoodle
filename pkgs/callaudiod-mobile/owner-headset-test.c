/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included by route-owner-test.c to use its deferred native/executor fixture. */
static void listed(CadRouteOwner *owner, const char *serial)
{
    if (!headset_context)
        headset_context = (pa_context *)0x100;
    cad_route_owner_refresh_headsets(owner);
    g_assert_nonnull(headset_scan);
    GTask *task = g_steal_pointer(&headset_scan);
    GPtrArray *cards = g_ptr_array_new_with_free_func((GDestroyNotify)cad_headset_free);
    if (serial) {
        CadHeadset card = {.card = 7,
                           .name = "bluez_card.fixture",
                           .serial = (char *)serial,
                           .label = "Headset",
                           .profile = "headset-head-unit",
                           .previous_profile = "a2dp-sink"};
        g_ptr_array_add(cards, cad_headset_copy(&card));
    }
    g_task_return_pointer(task, cards, (GDestroyNotify)g_ptr_array_unref);
    g_object_unref(task);
    flush();
}
static void headset_reply(gboolean success)
{
    g_assert_nonnull(headset_request);
    GTask *task = g_steal_pointer(&headset_request);
    if (g_str_equal(headset_operation, "headset:prepare")) {
        CadNativeReady *ready = NULL;
        if (success) {
            ready = g_new0(CadNativeReady, 1);
            ready->source = 31;
            ready->sink = 32;
            ready->source_properties = pa_proplist_new();
            ready->sink_properties = pa_proplist_new();
            pa_proplist_sets(ready->source_properties, "object.serial", "101");
            pa_proplist_sets(ready->sink_properties, "object.serial", "102");
        }
        g_task_return_pointer(task, ready, (GDestroyNotify)cad_native_ready_free);
    } else
        g_task_return_boolean(task, success);
    g_object_unref(task);
    flush();
}
static void assert_headset(const char *operation)
{
    g_assert_nonnull(headset_request);
    g_assert_cmpstr(headset_operation, ==, operation);
    g_assert_null(native_op);
    g_assert_null(request);
}
static void selected(GObject *object, GAsyncResult *result, gpointer data)
{
    selection_ok = cad_route_owner_select_finish(CAD_ROUTE_OWNER(object), result, NULL);
    selection_replies++;
}
static void select_route(CadRouteOwner *owner, const char *id)
{
    cad_route_owner_select_async(owner, id, selected, NULL);
    flush();
}
static void complete_bluetooth(void)
{
    assert_headset("headset:prepare");
    headset_reply(TRUE);
    assert_root("prepare");
    const char *serial;
    g_assert_true(g_variant_lookup(request_params, "source", "&s", &serial));
    g_assert_cmpstr(serial, ==, "101");
    g_assert_true(g_variant_lookup(request_params, "sink", "&s", &serial));
    g_assert_cmpstr(serial, ==, "102");
    root_reply(TRUE);
    assert_headset("headset:mute");
    headset_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
}
static void to_bluetooth(CadRouteOwner *owner)
{
    listed(owner, "1000");
    select_route(owner, "bluetooth:1000");
    assert_root("quiesce");
    root_reply(TRUE);
    complete_bluetooth();
    g_assert_true(selection_ok);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_BLUETOOTH);
}
static void complete_native(gboolean loudspeaker)
{
    assert_root("restore");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, loudspeaker);
    native_reply(TRUE);
    assert_native(CAD_OPERATION_MUTE_MIC, FALSE);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
}
static void end_headset(CadRouteOwner *owner, CadCallWatch *watch)
{
    command(owner, CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    assert_root("release");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(TRUE);
    finish(owner, watch);
}
static void headset_routes(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    to_bluetooth(owner);
    g_autofree char *id = cad_route_owner_get_route_id(owner);
    g_assert_cmpstr(id, ==, "bluetooth:1000");
    g_assert_cmpuint(cad_route_owner_get_source(owner), ==, 31);
    select_route(owner, "speaker");
    assert_root("quiesce");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(TRUE);
    complete_native(TRUE);
    g_assert_true(selection_ok);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_SPEAKER);
    g_assert_cmpuint(cad_route_owner_get_source(owner), ==, source);
    finish(owner, watch);
}
static void headset_mute_intent(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    to_bluetooth(owner);
    g_assert_null(cad_route_owner_observe_begin(owner, source));
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    assert_root("mute");
    gboolean muted = FALSE;
    g_assert_true(g_variant_lookup(request_params, "muted", "b", &muted));
    g_assert_true(muted);
    root_reply(TRUE);
    assert_headset("headset:mute");
    g_assert_true(headset_muted);
    headset_reply(TRUE);
    g_assert_null(request);
    gpointer token = cad_route_owner_observe_begin(owner, 31);
    g_assert_nonnull(token);
    cad_route_owner_observe_end(token, 31, FALSE);
    flush();
    assert_headset("headset:mute");
    g_assert_false(headset_muted);
    headset_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    end_headset(owner, watch);
}
static void headset_hangup_prepare(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    listed(owner, "1000");
    select_route(owner, "bluetooth:1000");
    root_reply(TRUE);
    assert_headset("headset:prepare");
    watch->active = FALSE;
    watch->epoch++;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    headset_reply(TRUE);
    assert_root("release");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(TRUE);
    native_reply(TRUE);
    g_assert_false(selection_ok);
    finish(owner, watch);
}
static void headset_disappears(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    to_bluetooth(owner);
    cad_route_owner_endpoint_removed(owner, TRUE, 31);
    flush();
    assert_root("quiesce");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(FALSE);
    complete_native(FALSE);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    finish(owner, watch);
}
static void headset_replace_preparing(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    listed(owner, "1000");
    select_route(owner, "bluetooth:1000");
    root_reply(TRUE);
    listed(owner, "1001");
    select_route(owner, "bluetooth:1001");
    headset_reply(TRUE);
    assert_root("quiesce");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(TRUE);
    complete_bluetooth();
    g_autofree char *id = cad_route_owner_get_route_id(owner);
    g_assert_cmpstr(id, ==, "bluetooth:1001");
    g_assert_cmpuint(selection_replies, ==, 2);
    g_assert_true(selection_ok);
    end_headset(owner, watch);
}
static void headset_restore_uncertain(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    to_bluetooth(owner);
    select_route(owner, "earpiece");
    root_reply(TRUE);
    fixture_lease->pending = TRUE;
    headset_reply(FALSE);
    complete_native(FALSE);
    select_route(owner, "bluetooth:1000");
    g_assert_false(selection_ok);
    g_assert_null(request);
    g_assert_null(headset_request);
    finish(owner, watch);
}
static void headset_query_failure(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    to_bluetooth(owner);
    cad_route_owner_refresh_headsets(owner);
    GTask *task = g_steal_pointer(&headset_scan);
    g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "List failed");
    g_object_unref(task);
    flush();
    /* A failed read is not evidence that the selected headset disappeared. */
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_BLUETOOTH);
    g_assert_null(request);
    g_assert_null(headset_request);
    end_headset(owner, watch);
}
static void headset_prepare_failure(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    listed(owner, "1000");
    select_route(owner, "bluetooth:1000");
    root_reply(TRUE);
    assert_headset("headset:prepare");
    headset_reply(FALSE);
    assert_root("release");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(TRUE);
    g_assert_false(selection_ok);
    finish(owner, watch);
}
static void headset_drained_during_restore(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    to_bluetooth(owner);
    select_route(owner, "earpiece");
    root_reply(TRUE);
    assert_headset("headset:restore");
    live_client->drained = TRUE;
    g_signal_emit(live_client, drained_signal, 0);
    flush();
    g_assert_null(native_op);
    headset_reply(TRUE);
    assert_root("bind");
    root_reply(TRUE);
    assert_root("quiesce");
    root_reply(TRUE);
    complete_native(FALSE);
    g_assert_true(selection_ok);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    finish(owner, watch);
}
static void headset_superseded_by_phone(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    listed(owner, "1000");
    select_route(owner, "bluetooth:1000");
    root_reply(TRUE);
    select_route(owner, "speaker");
    headset_reply(TRUE);
    assert_root("quiesce");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(TRUE);
    complete_native(TRUE);
    g_assert_cmpuint(selection_replies, ==, 2);
    g_assert_true(selection_ok);
    finish(owner, watch);
}
static void headset_autonomous_drain(gconstpointer data)
{
    gboolean hangup = GPOINTER_TO_INT(data);
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    to_bluetooth(owner);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    assert_root("mute");
    root_reply(TRUE);
    headset_reply(TRUE);
    live_client->drained = TRUE;
    g_signal_emit(live_client, drained_signal, 0);
    flush();
    assert_headset("headset:restore");
    headset_reply(FALSE);
    assert_root("bind");
    if (hangup) {
        watch->active = FALSE;
        watch->epoch++;
        g_signal_emit(watch, watch_signal, 0);
        flush();
    }
    root_reply(TRUE);
    if (hangup) {
        assert_root("release");
        root_reply(TRUE);
        assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
        native_reply(TRUE);
    } else {
        assert_root("quiesce");
        root_reply(TRUE);
        assert_root("restore");
        root_reply(TRUE);
        assert_native(CAD_OPERATION_ENABLE_SPEAKER, FALSE);
        native_reply(TRUE);
        assert_native(CAD_OPERATION_MUTE_MIC, TRUE);
        native_reply(TRUE);
        assert_root("mute");
        gboolean muted = FALSE;
        g_assert_true(g_variant_lookup(request_params, "muted", "b", &muted));
        g_assert_true(muted);
        root_reply(TRUE);
        g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
        g_assert_true(cad_route_owner_get_muted(owner));
    }
    finish(owner, watch);
}
static void recovery_waiting_call_refresh(gconstpointer data)
{
    gboolean initially_waiting = GPOINTER_TO_INT(data);
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    to_bluetooth(owner);
    if (initially_waiting) {
        watch->ready = FALSE;
        ++watch->epoch;
        g_signal_emit(watch, watch_signal, 0);
        flush();
    }
    live_client->drained = TRUE;
    g_signal_emit(live_client, drained_signal, 0);
    flush();
    assert_headset("headset:restore");
    /* Same call identity, while another listed Call proxy is unresolved. */
    watch->ready = FALSE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    headset_reply(TRUE);
    g_assert_null(native_op);
    g_assert_null(request);
    watch->ready = TRUE;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_root("bind");
    root_reply(TRUE);
    assert_root("quiesce");
    root_reply(TRUE);
    complete_native(FALSE);
    finish(owner, watch);
}
static void add_headset_tests(void)
{
    g_test_add_data_func("/owner/recovery-waiting-call-refresh", GINT_TO_POINTER(FALSE),
                        recovery_waiting_call_refresh);
    g_test_add_data_func("/owner/recovery-already-waiting-call-refresh", GINT_TO_POINTER(TRUE),
                        recovery_waiting_call_refresh);
    g_test_add_data_func("/owner/headset-autonomous-drain", GINT_TO_POINTER(FALSE),
                         headset_autonomous_drain);
    g_test_add_data_func("/owner/headset-hangup-during-recovery", GINT_TO_POINTER(TRUE),
                         headset_autonomous_drain);
    g_test_add_func("/owner/headset-query-failure", headset_query_failure);
    g_test_add_func("/owner/headset-prepare-failure", headset_prepare_failure);
    g_test_add_func("/owner/headset-drained-during-restore", headset_drained_during_restore);
    g_test_add_func("/owner/headset-superseded-by-phone", headset_superseded_by_phone);
    g_test_add_func("/owner/headset-routes", headset_routes);
    g_test_add_func("/owner/headset-mute-intent", headset_mute_intent);
    g_test_add_func("/owner/headset-hangup-prepare", headset_hangup_prepare);
    g_test_add_func("/owner/headset-disappears", headset_disappears);
    g_test_add_func("/owner/headset-replace-preparing", headset_replace_preparing);
    g_test_add_func("/owner/headset-restore-uncertain", headset_restore_uncertain);
}
