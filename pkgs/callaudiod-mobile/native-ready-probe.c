/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "native-ready.h"
#include <pulse/glib-mainloop.h>

typedef struct {
    GMainLoop *loop;
    pa_context *context;
    guint32 card;
    char *profile;
    gboolean started;
    gboolean success;
} Probe;

static gboolean expired(gpointer data)
{
    Probe *probe = data;
    g_main_loop_quit(probe->loop);
    return G_SOURCE_REMOVE;
}

static void ready(GObject *object, GAsyncResult *reply, gpointer data)
{
    Probe *probe = data;
    g_autoptr(GError) error = NULL;
    CadNativeReady *endpoints = cad_native_ready_finish(reply, &error);
    if (endpoints) {
        g_print("{\"ready\":true,\"sink\":%u,\"source\":%u,\"muted\":%s,"
                "\"controls_changed\":false}\n",
                endpoints->sink, endpoints->source, endpoints->muted ? "true" : "false");
        probe->success = TRUE;
    }
    cad_native_ready_free(endpoints);
    g_main_loop_quit(probe->loop);
}

static void card_info(pa_context *context, const pa_card_info *card, int eol, void *data)
{
    Probe *probe = data;
    if (eol) {
        if (eol < 0 || !probe->profile)
            g_main_loop_quit(probe->loop);
        else
            cad_native_ready_async(context, probe->card, probe->profile, NULL, ready, probe);
        return;
    }
    if (card && card->index == probe->card && card->active_profile2) {
        g_free(probe->profile);
        probe->profile = g_strdup(card->active_profile2->name);
    }
}

static void context_state(pa_context *context, void *data)
{
    Probe *probe = data;
    if (pa_context_get_state(context) == PA_CONTEXT_READY && !probe->started) {
        pa_operation *operation;
        probe->started = TRUE;
        operation = pa_context_get_card_info_by_index(context, probe->card, card_info, probe);
        if (operation)
            pa_operation_unref(operation);
        else
            g_main_loop_quit(probe->loop);
    } else if (pa_context_get_state(context) == PA_CONTEXT_FAILED ||
               pa_context_get_state(context) == PA_CONTEXT_TERMINATED) {
        g_main_loop_quit(probe->loop);
    }
}

int main(int argc, char **argv)
{
    Probe probe = {0};
    pa_glib_mainloop *pulse_loop;
    guint64 card;
    if (argc != 2 || !g_ascii_string_to_unsigned(argv[1], 10, 0, G_MAXUINT32 - 1, &card, NULL))
        return 2;
    probe.card = card;
    probe.loop = g_main_loop_new(NULL, FALSE);
    pulse_loop = pa_glib_mainloop_new(NULL);
    probe.context = pa_context_new(pa_glib_mainloop_get_api(pulse_loop), "Call route observation");
    pa_context_set_state_callback(probe.context, context_state, &probe);
    g_timeout_add_seconds(8, expired, &probe);
    if (pa_context_connect(probe.context, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) >= 0)
        g_main_loop_run(probe.loop);
    pa_context_set_state_callback(probe.context, NULL, NULL);
    pa_context_disconnect(probe.context);
    pa_context_unref(probe.context);
    pa_glib_mainloop_free(pulse_loop);
    g_main_loop_unref(probe.loop);
    g_free(probe.profile);
    if (!probe.success)
        g_print("{\"ready\":false,\"controls_changed\":false}\n");
    return probe.success ? 0 : 1;
}
