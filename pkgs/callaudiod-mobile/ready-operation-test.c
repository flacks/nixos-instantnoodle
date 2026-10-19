/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <gio/gio.h>
#include <pulse/pulseaudio.h>
#include "native-ready.h"

#define CALL_AUDIO_MODE_CALL 1
#define SND_USE_CASE_VERB_VOICECALL "Voice Call"
#define SND_USE_CASE_VERB_HIFI "HiFi"
enum { CAD_OPERATION_SELECT_MODE, CAD_OPERATION_ENABLE_SPEAKER, CAD_OPERATION_MUTE_MIC };
enum { CALL_AUDIO_MIC_OFF, CALL_AUDIO_MIC_ON };
typedef struct CadOperation {
    int type;
    gboolean success;
    void (*callback)(struct CadOperation *);
} CadOperation;
typedef struct {
    guint route_generation, speaker_generation;
    gboolean has_exclusive_voice_routes;
    int card_id, source_id, sink_id;
    guint audio_mode, speaker_state, mic_state;
    GObject *manager;
    pa_context *ctx;
    GList *operations;
} CadPulse;
typedef struct _CadPulseReadyOperation CadPulseReadyOperation;
typedef struct {
    CadPulse *pulse;
    CadOperation *op;
    guint value, route_generation, speaker_generation;
    char *target_profile;
    gboolean ready_checked;
    CadPulseReadyOperation *ready;
} CadPulseOperation;
struct _CadPulseReadyOperation {
    CadPulseOperation *operation;
    GCancellable *cancel;
};
static GTask *reply_task;
static unsigned completions;
static gboolean outcome;
static void operation_complete_cb(pa_context *, int, void *);
static void native_ready_cb(GObject *, GAsyncResult *, gpointer);

void cad_native_ready_async(pa_context *ctx, guint32 card, const char *profile,
                            GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
    g_assert_cmpuint(card, ==, 3);
    g_assert_cmpstr(profile, ==, "Voice Call (Earpiece, Mic2)");
    g_assert_null(reply_task);
    reply_task = g_task_new(NULL, cancel, cb, data);
}
void cad_native_ready_mode_async(pa_context *ctx, guint32 card, const char *verb,
                                 GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
    g_assert_cmpstr(verb, ==, SND_USE_CASE_VERB_VOICECALL);
    cad_native_ready_async(ctx, card, "Voice Call (Earpiece, Mic2)", cancel, cb, data);
}
CadNativeReady *cad_native_ready_finish(GAsyncResult *reply, GError **error)
{
    return g_task_propagate_pointer(G_TASK(reply), error);
}
void cad_native_ready_free(CadNativeReady *ready)
{
    g_free(ready);
}

static gboolean cad_manager_owns_route(void) { return FALSE; }
static void cad_manager_native_changed(void) { }

/* PRODUCTION FUNCTIONS */

static void completed(CadOperation *op)
{
    completions++;
    outcome = op->success;
}
static CadPulseOperation *start(CadPulse *pulse)
{
    CadPulseOperation *op = g_new0(CadPulseOperation, 1);
    op->op = g_new0(CadOperation, 1);
    op->op->type = CAD_OPERATION_SELECT_MODE;
    op->op->callback = completed;
    op->pulse = pulse;
    op->route_generation = pulse->route_generation;
    op->value = 1;
    op->target_profile = g_strdup("Voice Call (Earpiece, Mic2)");
    pulse->operations = g_list_append(pulse->operations, op);
    operation_complete_cb(pulse->ctx, 1, op);
    return op;
}
static void send_ready(void)
{
    g_assert_nonnull(reply_task);
    CadNativeReady *ready = g_new0(CadNativeReady, 1);
    ready->source = 8;
    ready->sink = 7;
    g_task_return_pointer(reply_task, ready, (GDestroyNotify)cad_native_ready_free);
    g_clear_object(&reply_task);
    while (g_main_context_iteration(NULL, FALSE))
        ;
}
int main(void)
{
    CadPulse pulse = {.route_generation = 1,
                      .card_id = 3,
                      .audio_mode = 1,
                      .source_id = 8,
                      .sink_id = 7,
                      .has_exclusive_voice_routes = TRUE,
                      .ctx = (pa_context *)1};
    start(&pulse);
    g_assert_cmpuint(completions, ==, 0);
    send_ready();
    g_assert_cmpuint(completions, ==, 1);
    g_assert_true(outcome);
    g_assert_null(pulse.operations);
    /* An endpoint removed after the list response is no longer ready. */
    start(&pulse);
    pulse.source_id = -1;
    send_ready();
    g_assert_cmpuint(completions, ==, 2);
    g_assert_false(outcome);
    pulse.source_id = 8;
    /* A newer route invalidates the delayed source confirmation. */
    start(&pulse);
    pulse.route_generation++;
    send_ready();
    g_assert_cmpuint(completions, ==, 3);
    g_assert_false(outcome);
    /* Cleanup can free its operation before cancellation completes. */
    CadPulseOperation *op = start(&pulse);
    operation_complete_cb(NULL, 0, op);
    g_assert_cmpuint(completions, ==, 4);
    send_ready();
    g_assert_cmpuint(completions, ==, 4);
    g_assert_null(pulse.operations);
    g_print("Native readiness delays completion, rejects supersession and drains cancellation.\n");
}
