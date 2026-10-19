/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "call-watch.h"

typedef struct {
    GMainLoop *loop;
    gboolean observed;
} Probe;

static void changed(CadCallWatch *watch, gpointer data)
{
    Probe *probe = data;
    if (!cad_call_watch_is_ready(watch))
        return;
    probe->observed = cad_call_watch_get_owner(watch) != NULL;
    g_print("{\"modem_owner\":%s,\"eligible_call\":%s,\"controls_changed\":false}\n",
            probe->observed ? "true" : "false", cad_call_watch_get_path(watch) ? "true" : "false");
    g_main_loop_quit(probe->loop);
}
static gboolean expired(gpointer data)
{
    Probe *probe = data;
    g_main_loop_quit(probe->loop);
    return G_SOURCE_REMOVE;
}
int main(void)
{
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    g_autoptr(CadCallWatch) watch = NULL;
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_autoptr(GSource) deadline = g_timeout_source_new_seconds(8);
    Probe probe = {.loop = loop};
    if (!bus)
        return 1;
    watch = cad_call_watch_new(bus);
    g_signal_connect(watch, "changed", G_CALLBACK(changed), &probe);
    g_source_set_callback(deadline, expired, &probe, NULL);
    g_source_attach(deadline, NULL);
    g_main_loop_run(loop);
    g_source_destroy(deadline);
    if (!probe.observed)
        g_print("{\"modem_owner\":false,\"controls_changed\":false}\n");
    return probe.observed ? 0 : 1;
}
