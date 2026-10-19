/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included by the owner fixture to exercise provider replacement boundaries. */
static void audio_server_loss_waits_for_live_call(void) {
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    native_reply(TRUE);
    root_reply(TRUE);
    g_assert_true(cad_route_owner_get_muted(owner));

    /* The modem call remains ACTIVE while the Pulse provider disappears.
     * Only positively drained PCM may enter a reconnect wait. */
    mode = CALL_AUDIO_MODE_UNKNOWN;
    speaker = CALL_AUDIO_SPEAKER_UNKNOWN;
    mic = CALL_AUDIO_MIC_UNKNOWN;
    cad_route_owner_native_changed(owner);
    flush();
    assert_root("release");
    root_reply(TRUE);
    g_assert_null(request);
    g_assert_null(native_op);
    g_assert_true(cad_route_owner_is_engaged(owner));
    g_assert_true(cad_route_owner_get_muted(owner));
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_UNKNOWN);

    /* Hangup while offline must end the lease without re-opening audio. */
    watch->active = FALSE;
    ++watch->serial;
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    if (native_op)
        native_reply(FALSE);
    g_assert_false(cad_route_owner_is_engaged(owner));
    finish(owner, watch);
}

static void audio_server_restores_default_provider(gconstpointer data) {
    gboolean change_route = GPOINTER_TO_INT(data);
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    native_reply(TRUE);
    root_reply(TRUE);
    mode = CALL_AUDIO_MODE_UNKNOWN;
    speaker = CALL_AUDIO_SPEAKER_UNKNOWN;
    mic = CALL_AUDIO_MIC_UNKNOWN;
    cad_route_owner_native_changed(owner);
    flush();
    assert_root("release");
    if (change_route)
        command(owner, CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    root_reply(TRUE);
    g_assert_null(native_op);

    /* A replacement server normally starts in HiFi, not VoiceCall. Its
     * initial unmuted source snapshot must not replace explicit call mute. */
    mode = CALL_AUDIO_MODE_DEFAULT;
    speaker = CALL_AUDIO_SPEAKER_OFF;
    mic = CALL_AUDIO_MIC_ON;
    source = 77;
    cad_route_owner_native_changed(owner);
    flush();
    /* The root executor must hold transmit before a replacement provider
     * selects VoiceCall and can restore a saved source mute state. */
    g_assert_null(native_op);
    assert_root("bind");
    root_reply(TRUE);
    assert_root("quiesce");
    root_reply(TRUE);
    assert_root("restore");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_CALL);
    native_reply(TRUE);
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, change_route);
    native_reply(TRUE);
    assert_native(CAD_OPERATION_MUTE_MIC, TRUE);
    native_reply(TRUE);
    assert_root("mute");
    gboolean muted = FALSE;
    g_assert_true(g_variant_lookup(request_params, "muted", "b", &muted));
    g_assert_true(muted);
    root_reply(TRUE);
    g_assert_true(cad_route_owner_get_muted(owner));
    g_assert_cmpint(cad_route_owner_get_route(owner), ==,
                    change_route ? CAD_ROUTE_SPEAKER : CAD_ROUTE_EARPIECE);
    g_assert_cmpuint(cad_route_owner_get_source(owner), ==, 77);
    finish(owner, watch);
}

static void audio_server_loss_with_autonomous_drain(void) {
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    mode = CALL_AUDIO_MODE_UNKNOWN;
    speaker = CALL_AUDIO_SPEAKER_UNKNOWN;
    mic = CALL_AUDIO_MIC_UNKNOWN;
    cad_route_owner_native_changed(owner);
    flush();
    assert_root("release");
    /* The executor can close paired PCM and send its drain event before
     * receiving release. The pending request then fails on the closed socket. */
    live_client->drained = TRUE;
    g_signal_emit(live_client, drained_signal, 0);
    root_reply(FALSE);
    g_assert_null(native_op);
    g_assert_null(request);
    g_assert_true(cad_route_owner_is_engaged(owner));
    watch->active = FALSE;
    ++watch->serial;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    native_reply(FALSE);
    finish(owner, watch);
}

static void lose_audio(CadRouteOwner* owner, gboolean released) {
    mode = CALL_AUDIO_MODE_UNKNOWN;
    speaker = CALL_AUDIO_SPEAKER_UNKNOWN;
    mic = CALL_AUDIO_MIC_UNKNOWN;
    cad_route_owner_native_changed(owner);
    flush();
    assert_root("release");
    root_reply(released);
    g_assert_null(request);
    g_assert_null(native_op);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_UNKNOWN);
}

static void offer_audio(CadRouteOwner* owner, CallAudioMode offered_mode) {
    mode = offered_mode;
    speaker = CALL_AUDIO_SPEAKER_OFF;
    mic = CALL_AUDIO_MIC_ON;
    ++source;
    cad_route_owner_native_changed(owner);
    flush();
}

static void restore_audio(gboolean select_mode, gboolean muted, gboolean loudspeaker) {
    assert_root("bind");
    root_reply(TRUE);
    assert_root("quiesce");
    root_reply(TRUE);
    assert_root("restore");
    root_reply(TRUE);
    if (select_mode) {
        assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_CALL);
        native_reply(TRUE);
    }
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, loudspeaker);
    native_reply(TRUE);
    assert_native(CAD_OPERATION_MUTE_MIC, muted);
    native_reply(TRUE);
    assert_root("mute");
    gboolean applied = !muted;
    g_assert_true(g_variant_lookup(request_params, "muted", "b", &applied));
    g_assert_cmpint(applied, ==, muted);
    root_reply(TRUE);
}

static void recovery_preserves_latest_mute(gconstpointer data) {
    gboolean default_mode = GPOINTER_TO_INT(data);
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    lose_audio(owner, TRUE);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    offer_audio(owner, default_mode ? CALL_AUDIO_MODE_DEFAULT : CALL_AUDIO_MODE_CALL);
    restore_audio(default_mode, TRUE, FALSE);
    g_assert_true(cad_route_owner_get_muted(owner));
    g_assert_true(last_success);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    finish(owner, watch);
}

static void recovery_ends_changed_call(gconstpointer data) {
    guint change = GPOINTER_TO_UINT(data);
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    lose_audio(owner, TRUE);
    if (change == 0)
        watch->active = FALSE;
    else if (change == 1)
        ++watch->serial;
    else
        watch->owner = ":1.19";
    ++watch->epoch;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(FALSE);
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    g_assert_null(request);
    g_assert_null(native_op);
    g_assert_false(cad_route_owner_is_engaged(owner));
    finish(owner, watch);
}

static void recovery_rejects_uncertain_release(void) {
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    lose_audio(owner, FALSE);
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    offer_audio(owner, CALL_AUDIO_MODE_CALL);
    g_assert_null(request);
    g_assert_null(native_op);
    g_assert_true(cad_route_owner_is_engaged(owner));
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_UNKNOWN);
    finish(owner, watch);
}

static void recovery_hangup_during_mode(void) {
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    lose_audio(owner, TRUE);
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    root_reply(TRUE);
    root_reply(TRUE);
    root_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_CALL);
    watch->active = FALSE;
    ++watch->serial;
    g_signal_emit(watch, watch_signal, 0);
    native_reply(TRUE);
    assert_root("release");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    native_reply(TRUE);
    g_assert_false(cad_route_owner_is_engaged(owner));
    g_assert_null(request);
    finish(owner, watch);
}

static void recovery_mode_failure_waits_for_new_provider(void) {
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    lose_audio(owner, TRUE);
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    root_reply(TRUE);
    root_reply(TRUE);
    root_reply(TRUE);
    assert_native(CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_CALL);
    /* A newer route during failed provider qualification must survive the
     * next reconnect, including after the controller is positively drained. */
    command(owner, CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    native_reply(FALSE);
    assert_root("release");
    root_reply(TRUE);
    for (guint i = 0; i < 3; ++i) {
        cad_route_owner_native_changed(owner);
        flush();
        g_assert_null(request);
        g_assert_null(native_op);
    }
    mode = CALL_AUDIO_MODE_UNKNOWN;
    cad_route_owner_native_changed(owner);
    flush();
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    restore_audio(TRUE, FALSE, TRUE);
    g_assert_false(cad_route_owner_get_muted(owner));
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_SPEAKER);
    finish(owner, watch);
}

static void recovery_during_initial_admission(gconstpointer data) {
    guint scenario = GPOINTER_TO_UINT(data);
    gboolean binding = scenario & 1;
    gboolean loudspeaker = !!(scenario & 2);
    CadCallWatch* watch;
    CadRouteOwner* owner = binding ? start_binding(&watch) : new_owner(&watch, FALSE, TRUE);
    flush();
    if (loudspeaker)
        command(owner, CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    mode = CALL_AUDIO_MODE_UNKNOWN;
    speaker = CALL_AUDIO_SPEAKER_UNKNOWN;
    mic = CALL_AUDIO_MIC_UNKNOWN;
    cad_route_owner_native_changed(owner);
    flush();
    if (binding) {
        root_reply(TRUE);
        assert_root("release");
        root_reply(TRUE);
    } else
        native_reply(FALSE);
    g_assert_null(request);
    g_assert_null(native_op);
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    restore_audio(TRUE, FALSE, loudspeaker);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==,
                    loudspeaker ? CAD_ROUTE_SPEAKER : CAD_ROUTE_EARPIECE);
    finish(owner, watch);
}

static void recovery_from_headset_provider_loss(void) {
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    to_bluetooth(owner);
    mode = CALL_AUDIO_MODE_UNKNOWN;
    speaker = CALL_AUDIO_SPEAKER_UNKNOWN;
    mic = CALL_AUDIO_MIC_UNKNOWN;
    headset_context = NULL;
    cad_route_owner_native_changed(owner);
    flush();
    assert_root("release");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(FALSE);
    g_assert_null(request);
    g_assert_null(native_op);
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    restore_audio(TRUE, FALSE, FALSE);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    finish(owner, watch);
}

static void recovery_waits_for_executor_socket(void) {
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    native_reply(TRUE);
    root_reply(TRUE);
    lose_audio(owner, TRUE);
    unavailable = TRUE;
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    g_assert_null(native_op);
    g_assert_null(request);
    g_assert_true(cad_route_owner_is_engaged(owner));
    g_assert_true(cad_route_owner_get_muted(owner));

    /* The executor can become reachable after the final Pulse event. A
     * bounded retry must restore this call without requiring another event. */
    unavailable = FALSE;
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (!request && g_get_monotonic_time() < deadline) {
        flush();
        g_usleep(1000);
    }
    restore_audio(TRUE, TRUE, FALSE);
    g_assert_true(cad_route_owner_get_muted(owner));
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    finish(owner, watch);
}

static void recovery_socket_retries_are_bounded(void) {
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    guint baseline = connection_attempts;
    lose_audio(owner, TRUE);
    unavailable = TRUE;
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);

    /* Advance real GLib sources without spending thirty seconds in a fixture.
     * Count actual connection attempts, rather than inspecting owner fields. */
    for (guint i = 0; i < 50; ++i) {
        GSource* retry = g_main_context_find_source_by_user_data(NULL, owner);
        if (!retry)
            break;
        g_source_set_ready_time(retry, 0);
        flush();
    }
    g_assert_cmpuint(connection_attempts - baseline, >, 1);
    g_assert_cmpuint(connection_attempts - baseline, <=, 30);
    g_assert_null(g_main_context_find_source_by_user_data(NULL, owner));
    g_assert_null(native_op);
    g_assert_null(request);
    g_assert_true(cad_route_owner_is_engaged(owner));
    guint stopped = connection_attempts;
    unavailable = FALSE;
    command(owner, CAD_OPERATION_ENABLE_SPEAKER, TRUE);
    cad_route_owner_native_changed(owner);
    flush();
    g_assert_cmpuint(connection_attempts, ==, stopped);
    g_assert_false(last_success);
    g_assert_null(request);

    /* A later provider replacement starts a fresh bounded window and keeps
     * the latest route, including a request made after the old window ended. */
    mode = CALL_AUDIO_MODE_UNKNOWN;
    cad_route_owner_native_changed(owner);
    flush();
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    restore_audio(TRUE, FALSE, TRUE);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_SPEAKER);
    finish(owner, watch);
}

static void recovery_socket_retry_cancellation(gconstpointer data) {
    guint scenario = GPOINTER_TO_UINT(data);
    CadCallWatch* watch;
    CadRouteOwner* owner = start(&watch);
    lose_audio(owner, TRUE);
    unavailable = TRUE;
    offer_audio(owner, CALL_AUDIO_MODE_DEFAULT);
    g_assert_nonnull(g_main_context_find_source_by_user_data(NULL, owner));
    if (scenario != 2) {
        if (scenario == 0)
            watch->active = FALSE;
        else
            watch->owner = ":1.29";
        ++watch->epoch;
        g_signal_emit(watch, watch_signal, 0);
        flush();
        native_reply(TRUE);
        g_assert_null(g_main_context_find_source_by_user_data(NULL, owner));
        g_assert_false(cad_route_owner_is_engaged(owner));
    }
    CadRouteOwner* weak = owner;
    g_object_add_weak_pointer(G_OBJECT(owner), (gpointer*)&weak);
    finish(owner, watch);
    g_assert_null(weak);
}

static void add_audio_recovery_tests(void) {
    g_test_add_func("/owner/audio-server-loss-live-call", audio_server_loss_waits_for_live_call);
    g_test_add_data_func("/owner/audio-server-default-provider", GINT_TO_POINTER(FALSE),
                         audio_server_restores_default_provider);
    g_test_add_data_func("/owner/audio-server-new-route-during-drain", GINT_TO_POINTER(TRUE),
                         audio_server_restores_default_provider);
    g_test_add_func("/owner/audio-server-autonomous-drain",
                    audio_server_loss_with_autonomous_drain);
    g_test_add_data_func("/owner/audio-server-call-provider-mute", GINT_TO_POINTER(FALSE),
                         recovery_preserves_latest_mute);
    g_test_add_data_func("/owner/audio-server-default-provider-mute", GINT_TO_POINTER(TRUE),
                         recovery_preserves_latest_mute);
    g_test_add_data_func("/owner/audio-server-hangup-offline", GUINT_TO_POINTER(0),
                         recovery_ends_changed_call);
    g_test_add_data_func("/owner/audio-server-reused-call-path", GUINT_TO_POINTER(1),
                         recovery_ends_changed_call);
    g_test_add_data_func("/owner/audio-server-new-modem-owner", GUINT_TO_POINTER(2),
                         recovery_ends_changed_call);
    g_test_add_func("/owner/audio-server-uncertain-release", recovery_rejects_uncertain_release);
    g_test_add_func("/owner/audio-server-hangup-during-mode", recovery_hangup_during_mode);
    g_test_add_func("/owner/audio-server-mode-failure",
                    recovery_mode_failure_waits_for_new_provider);
    g_test_add_data_func("/owner/audio-server-loss-during-confirm", GINT_TO_POINTER(FALSE),
                         recovery_during_initial_admission);
    g_test_add_data_func("/owner/audio-server-loss-during-bind", GINT_TO_POINTER(TRUE),
                         recovery_during_initial_admission);
    g_test_add_data_func("/owner/audio-server-speaker-during-confirm", GUINT_TO_POINTER(2),
                         recovery_during_initial_admission);
    g_test_add_data_func("/owner/audio-server-speaker-during-bind", GUINT_TO_POINTER(3),
                         recovery_during_initial_admission);
    g_test_add_func("/owner/audio-server-headset-fallback", recovery_from_headset_provider_loss);
    g_test_add_func("/owner/audio-server-delayed-executor", recovery_waits_for_executor_socket);
    g_test_add_func("/owner/audio-server-executor-retry-budget",
                    recovery_socket_retries_are_bounded);
    g_test_add_data_func("/owner/audio-server-executor-hangup", GUINT_TO_POINTER(0),
                         recovery_socket_retry_cancellation);
    g_test_add_data_func("/owner/audio-server-executor-replaced-call", GUINT_TO_POINTER(1),
                         recovery_socket_retry_cancellation);
    g_test_add_data_func("/owner/audio-server-executor-disposal", GUINT_TO_POINTER(2),
                         recovery_socket_retry_cancellation);
}
