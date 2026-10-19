/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included by route-owner-test.c: deferred adapter boundaries, not a second
 * profile implementation. The real adapter has separate Pulse callback tests. */
static pa_context *headset_context;
static guint headset_refs, selection_replies;
static gboolean selection_ok;
static GTask *headset_scan, *headset_request;
static const char *headset_operation;
static gboolean headset_muted;
struct _CadHeadsetLease {
    gboolean pending;
};
static CadHeadsetLease *fixture_lease;
pa_context *cad_pulse_get_context(void)
{
    return headset_context;
}
pa_context *pa_context_ref(pa_context *context)
{
    headset_refs++;
    return context;
}
void pa_context_unref(pa_context *context)
{
    g_assert_cmpuint(headset_refs, >, 0);
    headset_refs--;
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
CadHeadset *cad_headset_copy(const CadHeadset *h)
{
    CadHeadset *copy = g_new0(CadHeadset, 1);
    *copy = (CadHeadset){.card = h->card,
                         .name = g_strdup(h->name),
                         .serial = g_strdup(h->serial),
                         .label = g_strdup(h->label),
                         .profile = g_strdup(h->profile),
                         .previous_profile = g_strdup(h->previous_profile)};
    return copy;
}
CadHeadsetLease *cad_headset_lease_new(pa_context *context, const CadHeadset *headset)
{
    g_assert_null(fixture_lease);
    fixture_lease = g_new0(CadHeadsetLease, 1);
    return fixture_lease;
}
void cad_headset_lease_unref(CadHeadsetLease *lease)
{
    g_assert_true(lease == fixture_lease);
    g_clear_pointer(&fixture_lease, g_free);
}
gboolean cad_headset_lease_has_pending_profile(CadHeadsetLease *lease)
{
    return lease->pending;
}
void cad_headset_list_async(pa_context *context, GCancellable *cancel, GAsyncReadyCallback cb,
                            gpointer data)
{
    g_assert_null(headset_scan);
    headset_scan = g_task_new(NULL, cancel, cb, data);
}
GPtrArray *cad_headset_list_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}
static void headset_pending(const char *operation, GAsyncReadyCallback cb, gpointer data)
{
    g_assert_null(headset_request);
    headset_operation = operation;
    g_ptr_array_add(events, g_strdup(operation));
    headset_request = g_task_new(NULL, NULL, cb, data);
}
void cad_headset_prepare_async(CadHeadsetLease *lease, GCancellable *cancel, GAsyncReadyCallback cb,
                               gpointer data)
{
    headset_pending("headset:prepare", cb, data);
}
CadNativeReady *cad_headset_prepare_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}
void cad_headset_restore_async(CadHeadsetLease *lease, GCancellable *cancel, GAsyncReadyCallback cb,
                               gpointer data)
{
    headset_pending("headset:restore", cb, data);
}
gboolean cad_headset_restore_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}
void cad_headset_mute_async(CadHeadsetLease *lease, const CadNativeReady *ready, gboolean muted,
                            GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
    g_assert_nonnull(lease);
    g_assert_nonnull(ready);
    headset_muted = muted;
    headset_pending("headset:mute", cb, data);
}
gboolean cad_headset_mute_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}
void cad_native_ready_free(CadNativeReady *ready)
{
    if (!ready)
        return;
    pa_proplist_free(ready->source_properties);
    pa_proplist_free(ready->sink_properties);
    g_free(ready);
}
