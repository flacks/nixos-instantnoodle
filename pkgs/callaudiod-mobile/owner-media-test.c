/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included by the deferred owner fixture. The real Pulse adapter has its own
 * callback tests; this proves ordering against actual owner/controller state.
 */
static void media_reply(gboolean success)
{
    g_assert_nonnull(media_request);
    GTask *task = g_steal_pointer(&media_request);
    g_task_return_boolean(task, success);
    g_object_unref(task);
    flush();
}

static void phone_media_defaults_to_earpiece(void)
{
    CadCallWatch *watch;
    media_policy = cad_media_policy_new(NULL);
    media_policy->card = 1;
    media_policy->speaker = TRUE; /* Ordinary phone media plays on speakers. */
    CadRouteOwner *owner = new_owner(&watch, FALSE, TRUE);
    flush();
    native_reply(TRUE);
    assert_root("bind");
    root_reply(TRUE);
    media_reply(TRUE);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    g_assert_null(request);
    g_assert_null(native_op);
    finish(owner, watch);
    g_clear_object(&media_policy);
}

static CadRouteOwner *start_automatic_headset(CadCallWatch **out_watch)
{
    CadCallWatch *watch;
    media_policy = cad_media_policy_new(NULL);
    CadRouteOwner *owner = new_owner(&watch, FALSE, FALSE);
    listed(owner, "1000");
    watch->active = TRUE;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    native_reply(TRUE);
    assert_root("bind");
    root_reply(TRUE);
    assert_root("quiesce");
    root_reply(TRUE);
    assert_headset("headset:prepare");
    headset_reply(TRUE);
    /* No modem PCM until the new duplex endpoint's volume and defaults ACK. */
    g_assert_null(request);
    g_assert_nonnull(media_request);
    g_assert_cmpuint(media_sink, ==, 32);
    g_assert_cmpuint(media_source, ==, 31);
    media_reply(TRUE);
    assert_root("prepare");
    root_reply(TRUE);
    headset_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_BLUETOOTH);

    *out_watch = watch;
    return owner;
}

static void automatic_headset(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_automatic_headset(&watch);
    /* GNOME Sound chooses phone output; the same owner drains and restores
     * before publishing native settings. Mute intent remains per-call.
     */
    media_policy->card = 1;
    media_policy->speaker = TRUE;
    g_signal_emit(media_policy, media_signal, 0);
    flush();
    assert_root("quiesce");
    root_reply(TRUE);
    headset_reply(TRUE);
    assert_root("restore");
    root_reply(TRUE);
    native_reply(TRUE);
    g_assert_nonnull(media_request);
    g_assert_cmpuint(media_sink, ==, 52);
    g_assert_cmpuint(media_source, ==, source);
    media_reply(TRUE);
    native_reply(TRUE);
    root_reply(TRUE);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_SPEAKER);

    command(owner, CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    root_reply(TRUE);
    native_reply(TRUE);
    g_assert_true(media_restoring);
    g_assert_true(cad_route_owner_is_engaged(owner));
    media_reply(TRUE);
    g_assert_false(cad_route_owner_is_engaged(owner));
    g_assert_true(last_success);
    finish(owner, watch);
    g_clear_object(&media_policy);
}
static void native_profile_repair(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start(&watch);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    native_reply(TRUE);
    root_reply(TRUE);
    mode = CALL_AUDIO_MODE_DEFAULT; /* GNOME selected HiFi during the call. */
    cad_route_owner_native_changed(owner);
    flush();
    assert_root("release");
    root_reply(TRUE);
    assert_root("bind");
    restore_audio(TRUE, TRUE, FALSE);
    g_assert_true(cad_route_owner_get_muted(owner));
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_EARPIECE);
    finish(owner, watch);
}

static CadRouteOwner *start_media(CadCallWatch **watch)
{
    CadRouteOwner *owner = start(watch);
    media_policy = cad_media_policy_new(NULL);
    media_policy->card = 1;
    cad_route_owner_native_changed(owner);
    flush();
    media_reply(TRUE);
    return owner;
}

static void finish_media_headset(CadRouteOwner *owner, CadCallWatch *watch)
{
    assert_root("quiesce");
    root_reply(TRUE);
    assert_headset("headset:prepare");
    headset_reply(TRUE);
    media_reply(TRUE);
    assert_root("prepare");
    root_reply(TRUE);
    if (cad_route_owner_get_muted(owner)) {
        assert_root("mute");
        root_reply(TRUE);
    }
    assert_headset("headset:mute");
    headset_reply(TRUE);
    if (!cad_route_owner_get_muted(owner))
        root_reply(TRUE);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_BLUETOOTH);
    command(owner, CAD_OPERATION_SELECT_MODE, CALL_AUDIO_MODE_DEFAULT);
    root_reply(TRUE);
    headset_reply(TRUE);
    native_reply(TRUE);
    media_reply(TRUE);
    finish(owner, watch);
    g_clear_object(&media_policy);
}

static void headset_discovered_after_selection(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_media(&watch);
    media_policy->card = 7;
    g_signal_emit(media_policy, media_signal, 0);
    flush();
    g_assert_null(request);
    listed(owner, "1000");
    finish_media_headset(owner, watch);
}

static void selection_during_mute(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_media(&watch);
    listed(owner, "1000");
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    media_policy->card = 7;
    g_signal_emit(media_policy, media_signal, 0);
    flush();
    /* Serialize the new route after the existing source/modem mute ACKs. */
    assert_native(CAD_OPERATION_MUTE_MIC, TRUE);
    native_reply(TRUE);
    assert_root("mute");
    root_reply(TRUE);
    g_assert_true(cad_route_owner_get_muted(owner));
    finish_media_headset(owner, watch);
}

static void selection_during_output_write(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_media(&watch);
    listed(owner, "1000");
    select_route(owner, "speaker");
    root_reply(TRUE);
    root_reply(TRUE);
    native_reply(TRUE);
    g_assert_nonnull(media_request);
    media_policy->card = 7;
    g_signal_emit(media_policy, media_signal, 0);
    flush();
    /* Completing the older output write replaces the adapter snapshot. The
     * newer external choice must still win after source/modem controls ACK. */
    media_policy->card = 1;
    media_policy->speaker = TRUE;
    media_reply(TRUE);
    native_reply(TRUE);
    root_reply(TRUE);
    finish_media_headset(owner, watch);
}

static void explicit_route_after_media_selection(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_media(&watch);
    media_policy->card = 7;
    g_signal_emit(media_policy, media_signal, 0);
    flush();
    select_route(owner, "speaker");
    root_reply(TRUE);
    root_reply(TRUE);
    native_reply(TRUE);
    media_reply(TRUE);
    native_reply(TRUE);
    root_reply(TRUE);
    listed(owner, "1000");
    g_assert_null(request);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, CAD_ROUTE_SPEAKER);
    finish(owner, watch);
    g_clear_object(&media_policy);
}

static void hangup_before_media_discovery(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_media(&watch);
    media_policy->card = 7;
    g_signal_emit(media_policy, media_signal, 0);
    flush();
    watch->active = FALSE;
    g_signal_emit(watch, watch_signal, 0);
    flush();
    listed(owner, "1000");
    assert_root("release");
    root_reply(TRUE);
    native_reply(TRUE);
    media_reply(TRUE);
    g_assert_false(cad_route_owner_is_engaged(owner));
    g_assert_null(request);
    finish(owner, watch);
    g_clear_object(&media_policy);
}

static void complete_phone_output(CadRouteOwner *owner, gboolean speaker, gboolean muted)
{
    g_assert_null(headset_request);
    assert_root("restore");
    root_reply(TRUE);
    assert_native(CAD_OPERATION_ENABLE_SPEAKER, speaker);
    native_reply(TRUE);
    g_assert_cmpuint(media_source, ==, source);
    media_reply(TRUE);
    assert_native(CAD_OPERATION_MUTE_MIC, muted);
    native_reply(TRUE);
    assert_root("mute");
    gboolean applied = !muted;
    g_assert_true(g_variant_lookup(request_params, "muted", "b", &applied));
    g_assert_cmpint(applied, ==, muted);
    root_reply(TRUE);
    g_assert_cmpint(cad_route_owner_get_muted(owner), ==, muted);
    g_assert_null(request);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==,
                    speaker ? CAD_ROUTE_SPEAKER : CAD_ROUTE_EARPIECE);
}

static void automatic_headset_lost(gconstpointer data)
{
    gboolean drained = GPOINTER_TO_INT(data);
    CadCallWatch *watch;
    CadRouteOwner *owner = start_automatic_headset(&watch);
    /* The card list and media selection can both lag a dead headset. */
    if (drained) {
        command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
        root_reply(TRUE);
        headset_reply(TRUE);
        live_client->drained = TRUE;
        g_signal_emit(live_client, drained_signal, 0);
        flush();
    } else {
        cad_route_owner_endpoint_removed(owner, FALSE, 32);
        flush();
        assert_root("quiesce");
        root_reply(TRUE);
    }
    assert_headset("headset:restore");
    headset_reply(FALSE);
    if (drained) {
        assert_root("bind");
        root_reply(TRUE);
        assert_root("quiesce");
        root_reply(TRUE);
    }
    complete_phone_output(owner, FALSE, drained);
    g_autoptr(GVariant) routes = cad_route_owner_get_routes(owner);
    g_assert_cmpuint(g_variant_n_children(routes), ==, 2);
    /* Even a late list of the old card is not a new output selection. */
    listed(owner, "1000");
    g_assert_null(request);
    listed(owner, NULL);
    for (int i = 0; i < 2; i++) {
        select_route(owner, i == 0 ? "speaker" : "earpiece");
        assert_root("quiesce");
        root_reply(TRUE);
        complete_phone_output(owner, i == 0, drained);
        g_assert_true(selection_ok);
    }
    finish(owner, watch);
    g_clear_object(&media_policy);
}

static void headset_missing_during_prepare(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_media(&watch);
    listed(owner, "1000");
    select_route(owner, "bluetooth:1000");
    assert_root("quiesce");
    root_reply(TRUE);
    assert_headset("headset:prepare");
    GTask *task = g_steal_pointer(&headset_request);
    g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Card disappeared");
    g_object_unref(task);
    flush();
    assert_root("quiesce");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(FALSE);
    complete_phone_output(owner, FALSE, FALSE);
    g_assert_cmpuint(selection_replies, ==, 1);
    g_assert_false(selection_ok);
    finish(owner, watch);
    g_clear_object(&media_policy);
}

static void headset_missing_during_mute(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_automatic_headset(&watch);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    assert_root("mute");
    root_reply(TRUE);
    assert_headset("headset:mute");
    /* The selected source can disappear before the subscription event. */
    GTask *task = g_steal_pointer(&headset_request);
    g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Source disappeared");
    g_object_unref(task);
    flush();
    assert_root("quiesce");
    root_reply(TRUE);
    assert_headset("headset:restore");
    headset_reply(FALSE);
    complete_phone_output(owner, FALSE, TRUE);
    g_assert_true(last_success);
    g_autoptr(GVariant) routes = cad_route_owner_get_routes(owner);
    g_assert_cmpuint(g_variant_n_children(routes), ==, 2);
    finish(owner, watch);
    g_clear_object(&media_policy);
}

static void headset_lost_during_unmute(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_automatic_headset(&watch);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_OFF);
    root_reply(TRUE);
    headset_reply(TRUE);
    command(owner, CAD_OPERATION_MUTE_MIC, CALL_AUDIO_MIC_ON);
    assert_headset("headset:mute");
    cad_route_owner_endpoint_removed(owner, TRUE, 31);
    flush();
    /* Even a late success must not release TX on the obsolete path. */
    headset_reply(TRUE);
    assert_root("quiesce");
    root_reply(TRUE);
    headset_reply(FALSE);
    complete_phone_output(owner, FALSE, FALSE);
    g_assert_true(last_success);
    finish(owner, watch);
    g_clear_object(&media_policy);
}

static void headset_lost_during_output(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_media(&watch);
    listed(owner, "1000");
    select_route(owner, "bluetooth:1000");
    root_reply(TRUE);
    headset_reply(TRUE);
    g_assert_cmpuint(media_sink, ==, 32);
    listed(owner, NULL);
    media_reply(FALSE);
    assert_root("quiesce");
    root_reply(TRUE);
    headset_reply(FALSE);
    complete_phone_output(owner, FALSE, FALSE);
    g_assert_cmpuint(selection_replies, ==, 1);
    g_assert_false(selection_ok);
    finish(owner, watch);
    g_clear_object(&media_policy);
}

static void explicit_speaker_during_headset_loss(void)
{
    CadCallWatch *watch;
    CadRouteOwner *owner = start_automatic_headset(&watch);
    select_route(owner, "speaker");
    root_reply(TRUE);
    assert_headset("headset:restore");
    live_client->drained = TRUE;
    g_signal_emit(live_client, drained_signal, 0);
    flush();
    headset_reply(TRUE);
    assert_root("bind");
    root_reply(TRUE);
    assert_root("quiesce");
    root_reply(TRUE);
    complete_phone_output(owner, TRUE, FALSE);
    g_assert_true(selection_ok);
    finish(owner, watch);
    g_clear_object(&media_policy);
}
