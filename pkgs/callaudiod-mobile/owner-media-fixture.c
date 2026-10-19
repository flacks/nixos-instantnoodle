/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Deferred desktop metadata/volume adapter for the production route owner. */
struct _CadMediaPolicy {
    GObject parent;
    guint32 card;
    gboolean speaker;
};
G_DEFINE_TYPE(CadMediaPolicy, cad_media_policy, G_TYPE_OBJECT)
static guint media_signal;
static CadMediaPolicy *media_policy;
static GTask *media_request;
static gboolean media_restoring;
static guint32 media_sink, media_source;
static void cad_media_policy_class_init(CadMediaPolicyClass *klass)
{
    media_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                NULL, NULL, G_TYPE_NONE, 0);
}
static void cad_media_policy_init(CadMediaPolicy *self) { self->card = 7; }
CadMediaPolicy *cad_media_policy_new(pa_context *context)
{
    return g_object_new(CAD_TYPE_MEDIA_POLICY, NULL);
}
void cad_media_policy_refresh(CadMediaPolicy *self) {}
void cad_media_policy_begin(CadMediaPolicy *self) {}
void cad_media_policy_end_async(CadMediaPolicy *self, GAsyncReadyCallback cb, gpointer data)
{
    g_assert_null(media_request);
    media_restoring = TRUE;
    media_request = g_task_new(self, NULL, cb, data);
}
guint32 cad_media_policy_get_card(CadMediaPolicy *self) { return self->card; }
gboolean cad_media_policy_get_speaker(CadMediaPolicy *self) { return self->speaker; }
void cad_media_policy_route_async(CadMediaPolicy *self, guint32 sink, guint32 source,
                                  GAsyncReadyCallback cb, gpointer data)
{
    g_assert_null(media_request);
    media_restoring = FALSE;
    media_sink = sink;
    media_source = source;
    media_request = g_task_new(self, NULL, cb, data);
}
gboolean cad_media_policy_route_finish(CadMediaPolicy *self, GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}
