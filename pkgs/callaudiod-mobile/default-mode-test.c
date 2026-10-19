/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <gio/gio.h>
#include <pulse/pulseaudio.h>

enum { CAD_OPERATION_SELECT_MODE, CAD_OPERATION_ENABLE_SPEAKER, CAD_OPERATION_MUTE_MIC };
typedef enum { CALL_AUDIO_MODE_DEFAULT, CALL_AUDIO_MODE_CALL } CallAudioMode;
typedef struct CadOperation {
    int type;
    gboolean success;
    void (*callback)(struct CadOperation *);
} CadOperation;
typedef struct {
    guint route_generation, speaker_generation;
    gboolean has_voice_profile, has_exclusive_voice_routes;
    int card_id, sink_id;
    CallAudioMode requested_mode;
    char *earpiece_port;
    pa_context *ctx;
    GList *operations;
    gpointer media;
} CadPulse;
typedef struct {
    CadPulse *pulse;
    CadOperation *op;
    guint route_generation, speaker_generation, value;
} CadPulseOperation;
static CadPulse pulse;
static gboolean owned;
static guint unmutes, profile_requests;
static CadPulseOperation *pending;
static CadPulse *cad_pulse_get_default(void) { return &pulse; }
static void cad_media_policy_begin(gpointer media) { g_assert_null(media); }
gboolean cad_manager_owns_route(void) { return owned; }
static void cad_pulse_mute_mic(gboolean mute, CadOperation *op)
{
    g_assert_false(mute);
    unmutes++;
    g_free(op);
}
static void cad_pulse_enable_speaker(gboolean enable, CadOperation *op)
{
    g_assert_not_reached();
}
static void operation_complete_cb(pa_context *ctx, int success, void *data)
{
    CadPulseOperation *op = data;
    pulse.operations = g_list_remove(pulse.operations, op);
    g_free(op->op);
    g_free(op);
}
static void set_card_profile(pa_context *ctx, const pa_card_info *info, int eol, void *data)
{
    g_assert_not_reached();
}
static void set_output_port(pa_context *ctx, const pa_sink_info *info, int eol, void *data)
{
    g_assert_not_reached();
}
pa_context_state_t pa_context_get_state(const pa_context *ctx) { return PA_CONTEXT_READY; }
pa_operation *pa_context_get_card_info_by_index(pa_context *ctx, uint32_t index,
                                                pa_card_info_cb_t callback, void *data)
{
    g_assert_null(pending);
    profile_requests++;
    pending = data;
    return (pa_operation *)1;
}
pa_operation *pa_context_get_sink_info_by_index(pa_context *ctx, uint32_t index,
                                                pa_sink_info_cb_t callback, void *data)
{
    g_assert_not_reached();
}
void pa_operation_unref(pa_operation *op) { }

/* PRODUCTION SELECT MODE */

int main(void)
{
    for (int owner = 0; owner < 2; ++owner) {
        for (int exclusive = 0; exclusive < 2; ++exclusive) {
            owned = owner;
            unmutes = profile_requests = 0;
            pulse = (CadPulse){.ctx = (pa_context *)1, .has_voice_profile = TRUE,
                               .has_exclusive_voice_routes = exclusive};
            CadOperation *op = g_new0(CadOperation, 1);
            op->type = CAD_OPERATION_SELECT_MODE;
            cad_pulse_select_mode(CALL_AUDIO_MODE_DEFAULT, op);
            g_assert_cmpuint(profile_requests, ==, 1);
            /* The executor has closed the ordinary gate. Do not reopen it
             * while the old voice profile can still carry an active call. */
            g_assert_cmpuint(unmutes, ==, !(owner && exclusive));
            operation_complete_cb(NULL, FALSE, pending);
            pending = NULL;
            g_assert_null(pulse.operations);
            g_assert_cmpuint(unmutes, ==, !(owner && exclusive));
        }
    }
    g_print("Owned DEFAULT keeps TX muted; legacy automatic unmute is unchanged.\n");
}
