/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "headset.h"
#include <pulse/glib-mainloop.h>

typedef struct {
    GMainLoop *loop;
    gboolean started, success;
} Probe;

static void listed(GObject *object, GAsyncResult *reply, gpointer data)
{
    Probe *probe = data;
    g_autoptr(GPtrArray) cards = cad_headset_list_finish(reply, NULL);
    if (cards) {
        guint i;
        /* No addresses, labels, node names or card identifiers are printed. */
        g_print("available_duplex_headsets=%u\n", cards->len);
        for (i = 0; i < cards->len; i++) {
            CadHeadset *headset = g_ptr_array_index(cards, i);
            g_print("preferred_codec_profile=%s\n", headset->profile);
        }
        probe->success = TRUE;
    }
    g_main_loop_quit(probe->loop);
}

static void context_state(pa_context *context, void *data)
{
    Probe *probe = data;
    if (pa_context_get_state(context) == PA_CONTEXT_READY && !probe->started) {
        probe->started = TRUE;
        cad_headset_list_async(context, NULL, listed, probe);
    } else if (!probe->started && (pa_context_get_state(context) == PA_CONTEXT_FAILED ||
                                   pa_context_get_state(context) == PA_CONTEXT_TERMINATED)) {
        g_main_loop_quit(probe->loop);
    }
}

static gboolean connect_expired(gpointer data)
{
    Probe *probe = data;
    if (!probe->started)
        g_main_loop_quit(probe->loop);
    return G_SOURCE_REMOVE;
}

int main(void)
{
    Probe probe = {0};
    pa_glib_mainloop *pulse_loop;
    pa_context *context;
    GSource *deadline = g_timeout_source_new_seconds(8);
    probe.loop = g_main_loop_new(NULL, FALSE);
    pulse_loop = pa_glib_mainloop_new(NULL);
    context = pa_context_new(pa_glib_mainloop_get_api(pulse_loop), "Call headset observation");
    pa_context_set_state_callback(context, context_state, &probe);
    g_source_set_callback(deadline, connect_expired, &probe, NULL);
    g_source_attach(deadline, NULL);
    if (pa_context_connect(context, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) >= 0)
        g_main_loop_run(probe.loop);
    g_source_destroy(deadline);
    g_source_unref(deadline);
    pa_context_set_state_callback(context, NULL, NULL);
    pa_context_disconnect(context);
    pa_context_unref(context);
    pa_glib_mainloop_free(pulse_loop);
    g_main_loop_unref(probe.loop);
    g_print("controls_changed=false\n");
    return probe.success ? 0 : 1;
}
