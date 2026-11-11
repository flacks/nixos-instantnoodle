#!/usr/bin/env python3
"""Execute actual GVC capture callbacks with real GLib and libpulse headers."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

root = Path(sys.argv[1])
source = (root / "subprojects/gvc/gvc-mixer-control.c").read_text()

def function(name):
    match = re.search(r"(?m)^(?:static )?(?:void|gboolean|guint64)\n" + name + r" \(", source)
    assert match, "Missing actual capture callback: " + name
    return source[match.start():source.index("\n}", match.start()) + 2]

preamble = r"""
#include <glib.h>
#include <pulse/pulseaudio.h>
#include <stdio.h>
#undef G_OBJECT
#define G_OBJECT(x) (x)
#define g_object_ref(x) (x)
#define g_object_unref(x) ((void)(x))
#define g_object_notify_by_pspec(...) ((void)0)
#undef g_debug
#define g_debug(...) ((void)0)
#undef g_warning
#define g_warning(...) ((void)0)
#define g_signal_emit(...) ((void)0)
#define GVC_IS_MIXER_CONTROL(c) ((c)!=NULL)
#define GVC_MIXER_CONTROL(c) ((GvcMixerControl *)(c))
typedef struct { guint index; gboolean corked,virtual,event; } GvcMixerStream;
typedef int GvcChannelMap;
typedef struct { GHashTable *source_outputs,*clients; gboolean capture_active,capture_ready,capture_snapshot_ready,capture_subscribed,capture_failed; pa_context *pa_context; GHashTable *capture_versions; GList *capture_queries; guint64 capture_serial,capture_generation; int n_outstanding,state; guint reconnect_id; gboolean playback_subscribed,playback_snapshot_ready,playback_ready; } ControlPrivate;
typedef struct { ControlPrivate *priv; } GvcMixerControl;
struct pa_context { int error; pa_context_state_t state; };
struct pa_operation { pa_source_output_info_cb_t callback; void *data; };
static pa_operation *last_operation;
static guint live_operations,cancellations;
static gboolean null_operation;
int pa_context_errno(const pa_context *c) { return c->error; }
void pa_operation_cancel(pa_operation *o) { (void)o;cancellations++; }
void pa_operation_unref(pa_operation *o) { live_operations--;g_free(o); }
pa_operation *pa_context_get_source_output_info_list(pa_context *c,pa_source_output_info_cb_t cb,void *data) {
    (void)c;if(null_operation)return NULL;
    last_operation=g_new0(pa_operation,1);last_operation->callback=cb;last_operation->data=data;live_operations++;return last_operation;
}
pa_operation *pa_context_get_source_output_info(pa_context *c,uint32_t index,pa_source_output_info_cb_t cb,void *data) {
    (void)index;return pa_context_get_source_output_info_list(c,cb,data);
}
pa_context_state_t pa_context_get_state(const pa_context *c) { return c->state; }
#define GVC_STATE_FAILED 3
#define RECONNECT_DELAY 5
static gboolean idle_reconnect(gpointer p) { (void)p;return FALSE; }
static void gvc_mixer_control_ready(GvcMixerControl *c) { (void)c; }
static void req_update_source_output_info(GvcMixerControl *,int);
#define remove_sink(c,i) ((void)(c),(void)(i))
#define remove_source(c,i) ((void)(c),(void)(i))
#define remove_sink_input(c,i) ((void)(c),(void)(i))
#define remove_client(c,i) ((void)(c),(void)(i))
#define remove_card(c,i) ((void)(c),(void)(i))
#define req_update_sink_info(c,i) ((void)(c),(void)(i))
#define req_update_source_info(c,i) ((void)(c),(void)(i))
#define req_update_sink_input_info(c,i) ((void)(c),(void)(i))
#define update_sink_input(c,i) ((void)(c),(void)(i))
#define req_update_client_info(c,i) ((void)(c),(void)(i))
#define req_update_server_info(c,i) ((void)(c),(void)(i))
#define req_update_card(c,i) ((void)(c),(void)(i))
static void dec_outstanding(GvcMixerControl *c) { c->priv->n_outstanding--; }
static void remove_source_output(GvcMixerControl *,guint);
static GvcMixerStream pool[32];
static GvcChannelMap *gvc_channel_map_new_from_pa_channel_map(const pa_channel_map *m) { return (void *)m; }
static GvcMixerStream *gvc_mixer_source_output_new(pa_context *c,guint i,GvcChannelMap *m) {
    (void)c;(void)m;g_assert_cmpuint(i,<,G_N_ELEMENTS(pool));pool[i]=(GvcMixerStream){.index=i,.corked=TRUE};return &pool[i];
}
static void gvc_mixer_stream_set_is_corked(GvcMixerStream *s,gboolean v) { s->corked=v; }
static void gvc_mixer_stream_set_is_virtual(GvcMixerStream *s,gboolean v) { s->virtual=v; }
static gboolean gvc_mixer_stream_get_is_corked(GvcMixerStream *s) { return s->corked; }
static gboolean gvc_mixer_stream_is_virtual(GvcMixerStream *s) { return s->virtual; }
static gboolean gvc_mixer_stream_is_event_stream(GvcMixerStream *s) { return s->event; }
static void set_is_event_stream_from_proplist(GvcMixerStream *s,pa_proplist *p) { s->event=p!=NULL; }
#define gvc_mixer_stream_set_name(s,v) ((void)(s),(void)(v))
#define gvc_mixer_stream_set_description(...) ((void)0)
#define set_application_id_from_proplist(...) ((void)0)
#define gvc_mixer_stream_set_volume(s,v) ((void)(s),(void)(v))
#define gvc_mixer_stream_set_is_muted(...) ((void)0)
#define set_icon_name_from_proplist(...) ((void)0)
#define gvc_mixer_stream_get_id(s) ((s)->index)
#define add_stream(...) ((void)0)
#define remove_stream(...) ((void)0)
pa_volume_t pa_cvolume_max(const pa_cvolume *v) { (void)v;return 0; }
"""

main = r"""
int main(void) {
    ControlPrivate priv={.source_outputs=g_hash_table_new(g_direct_hash,g_direct_equal),.clients=g_hash_table_new(g_direct_hash,g_direct_equal)};
    pa_context context={0},stale={0};priv.pa_context=&context;priv.capture_versions=g_hash_table_new_full(g_direct_hash,g_direct_equal,NULL,g_free);
    GvcMixerControl c={.priv=&priv};
    pa_source_output_info i={.index=1,.client=3,.corked=FALSE,.mute=TRUE};
    update_source_output(&c,&i);g_assert_true(gvc_mixer_control_get_capture_active(&c));
    i.index=2;update_source_output(&c,&i);i.index=1;i.corked=TRUE;update_source_output(&c,&i);
    g_assert_true(gvc_mixer_control_get_capture_active(&c));
    remove_source_output(&c,2);g_assert_false(gvc_mixer_control_get_capture_active(&c));
    i.corked=FALSE;i.client=PA_INVALID_INDEX;update_source_output(&c,&i);g_assert_false(gvc_mixer_control_get_capture_active(&c));
    i.client=3;i.proplist=(pa_proplist *)1;update_source_output(&c,&i);g_assert_false(gvc_mixer_control_get_capture_active(&c));
    i.proplist=NULL;i.source=17;update_source_output(&c,&i);g_assert_true(gvc_mixer_control_get_capture_active(&c));
    remove_source_output(&c,1);g_assert_false(gvc_mixer_control_get_capture_active(&c));
    req_update_source_output_info(&c,-1);pa_operation *full=last_operation;
    g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    full->callback(&context,NULL,1,full->data);g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    set_capture_subscribed(&c,TRUE);g_assert_true(gvc_mixer_control_get_capture_ready(&c));
    req_update_source_output_info(&c,1);pa_operation *first=last_operation;g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    remove_source_output(&c,1);i.corked=FALSE;first->callback(&context,&i,0,first->data);first->callback(&context,NULL,1,first->data);
    g_assert_false(gvc_mixer_control_get_capture_active(&c));g_assert_true(gvc_mixer_control_get_capture_ready(&c));
    req_update_source_output_info(&c,1);first=last_operation;
    req_update_source_output_info(&c,1);pa_operation *second=last_operation;
    i.corked=FALSE;second->callback(&context,&i,0,second->data);second->callback(&context,NULL,1,second->data);
    i.corked=TRUE;first->callback(&context,&i,0,first->data);first->callback(&context,NULL,1,first->data);
    g_assert_true(gvc_mixer_control_get_capture_active(&c));g_assert_true(gvc_mixer_control_get_capture_ready(&c));
    req_update_source_output_info(&c,-1);full=last_operation;
    remove_source_output(&c,1);i.corked=FALSE;full->callback(&context,&i,0,full->data);full->callback(&context,NULL,1,full->data);
    g_assert_false(gvc_mixer_control_get_capture_active(&c));
    /* A replacement wins over rows belonging to an older full snapshot. */
    req_update_source_output_info(&c,-1);full=last_operation;
    remove_source_output(&c,1);req_update_source_output_info(&c,1);second=last_operation;
    i.corked=TRUE;second->callback(&context,&i,0,second->data);second->callback(&context,NULL,1,second->data);
    i.corked=FALSE;full->callback(&context,&i,0,full->data);
    g_assert_false(gvc_mixer_control_get_capture_active(&c));
    full->callback(&context,NULL,1,full->data);g_assert_true(gvc_mixer_control_get_capture_ready(&c));
    /* Full snapshot/ack cannot outrun an already admitted indexed query. */
    for(guint order=0;order<2;order++) {
        set_capture_subscribed(&c,FALSE);req_update_source_output_info(&c,-1);full=last_operation;
        req_update_source_output_info(&c,2);second=last_operation;
        if(order==0)set_capture_subscribed(&c,TRUE);
        full->callback(&context,NULL,1,full->data);
        g_assert_false(gvc_mixer_control_get_capture_ready(&c));
        if(order==1)set_capture_subscribed(&c,TRUE);
        _pa_context_get_sink_input_list_cb(&context,NULL,1,&c);
        g_assert_false(gvc_mixer_control_get_capture_ready(&c));
        i.index=2;i.corked=TRUE;second->callback(&context,&i,0,second->data);second->callback(&context,NULL,1,second->data);
        g_assert_true(gvc_mixer_control_get_capture_ready(&c));remove_source_output(&c,2);
    }
    i.index=1;
    req_update_source_output_info(&c,1);first=last_operation;context.error=PA_ERR_NOENTITY;
    first->callback(&context,NULL,-1,first->data);g_assert_true(gvc_mixer_control_get_capture_ready(&c));
    req_update_source_output_info(&c,1);first=last_operation;context.error=PA_ERR_INTERNAL;
    first->callback(&context,NULL,-1,first->data);g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    req_update_source_output_info(&c,-1);full=last_operation;
    full->callback(&stale,NULL,1,full->data);g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    full->callback(&context,NULL,1,full->data);g_assert_true(gvc_mixer_control_get_capture_ready(&c));
    set_capture_subscribed(&c,FALSE);g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    req_update_source_output_info(&c,-1);full=last_operation;
    set_capture_subscribed(&c,TRUE);g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    full->callback(&context,NULL,-1,full->data);g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    null_operation=TRUE;req_update_source_output_info(&c,-1);g_assert_false(gvc_mixer_control_get_capture_ready(&c));null_operation=FALSE;
    req_update_source_output_info(&c,-1);full=last_operation;full->callback(&context,NULL,1,full->data);
    req_update_source_output_info(&c,1);g_assert_cmpuint(live_operations,==,1);
    invalidate_capture(&c);g_assert_false(gvc_mixer_control_get_capture_ready(&c));g_assert_cmpuint(live_operations,==,0);g_assert_cmpuint(cancellations,==,1);g_assert_null(priv.capture_queries);
    _pa_context_playback_subscribed_cb(&stale,TRUE,&c);g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    _pa_context_playback_subscribed_cb(&context,TRUE,&c);
    req_update_source_output_info(&c,-1);full=last_operation;full->callback(&context,NULL,1,full->data);g_assert_true(gvc_mixer_control_get_capture_ready(&c));
    _pa_context_subscribe_cb(&stale,PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT|PA_SUBSCRIPTION_EVENT_NEW,1,&c);g_assert_null(priv.capture_queries);
    _pa_context_subscribe_cb(&context,PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT|PA_SUBSCRIPTION_EVENT_NEW,1,&c);first=last_operation;g_assert_false(gvc_mixer_control_get_capture_ready(&c));
    i.corked=FALSE;first->callback(&context,&i,0,first->data);first->callback(&context,NULL,1,first->data);g_assert_true(gvc_mixer_control_get_capture_active(&c));
    _pa_context_subscribe_cb(&stale,PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT|PA_SUBSCRIPTION_EVENT_REMOVE,1,&c);g_assert_true(gvc_mixer_control_get_capture_active(&c));
    req_update_source_output_info(&c,1);context.state=PA_CONTEXT_FAILED;_pa_context_state_cb(&context,&c);
    g_assert_false(gvc_mixer_control_get_capture_ready(&c));g_assert_null(priv.capture_queries);g_assert_cmpuint(live_operations,==,0);
    if(priv.reconnect_id)g_source_remove(priv.reconnect_id);
    g_hash_table_destroy(priv.capture_versions);priv.capture_versions=NULL;
    g_log_set_always_fatal(G_LOG_LEVEL_CRITICAL);invalidate_capture(&c);
    g_hash_table_destroy(priv.source_outputs);g_hash_table_destroy(priv.clients);
    puts("Capture: activity, snapshot/query authority, races and cancellation pass");return 0;
}
"""

names = ["update_source_output", "remove_source_output", "_pa_context_get_source_output_info_cb", "req_update_source_output_info", "set_playback_ready", "_pa_context_get_sink_input_info_cb", "_pa_context_get_sink_input_list_cb", "_pa_context_playback_subscribed_cb", "_pa_context_subscribe_cb", "_pa_context_state_cb"]
start = source.find("/* Capture query ownership. */")
end = source.find("/* End capture query ownership. */", start)
assert start >= 0 and end > start, "Missing authoritative capture query ownership"
owned = source[start:end]
flags = os.environ.get("GIO_TEST_CFLAGS")
libs = os.environ.get("GIO_TEST_LIBS")
if flags is None:
    flags = subprocess.check_output(["pkg-config", "--cflags", "gio-2.0", "libpulse"], text=True)
if libs is None:
    libs = subprocess.check_output(["pkg-config", "--libs", "gio-2.0"], text=True)
flags += " " + os.environ.get("PULSE_TEST_CFLAGS", "")
with tempfile.TemporaryDirectory(prefix="gvc-capture-") as tmp:
    path = Path(tmp) / "capture.c"
    path.write_text(preamble + owned + "\n".join(function(n) for n in names) + main)
    exe = Path(tmp) / "capture"
    subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", *shlex.split(flags), str(path), *shlex.split(libs), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
