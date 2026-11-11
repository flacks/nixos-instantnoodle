#!/usr/bin/env python3
"""Run real GVC callbacks against bounded external audio/object test doubles.

The first regression catches dropping the server's corked state. In particular,
GVC's volume-operation flag must not masquerade as playback activity.
"""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

root = Path(sys.argv[1])
if (root / "subprojects/gvc").is_dir():
    root = root / "subprojects/gvc"
source = (root / "gvc-mixer-control.c").read_text()

def function(text, name):
    found = re.search(r"(?m)^(?:static )?(?:void|gboolean|guint|guint32)\n" + re.escape(name) + r" \(", text)
    if found is None:
        raise AssertionError("Missing actual callback: " + name)
    end = text.index("\n}", found.start()) + 2
    code = text[found.start():end]
    if name == "_pa_context_subscribe_cb":
        # Upstream's callback intentionally ignored context before this fix.
        code = re.sub(r"pa_context\s+\*context", "pa_context *context __attribute__((unused))", code, count=1)
    return code

preamble = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int gboolean;
typedef unsigned guint, guint32, pa_volume_t;
typedef void *gpointer;
#define TRUE 1
#define FALSE 0
#define PA_INVALID_INDEX ((guint)-1)
#define GUINT_TO_POINTER(x) ((void *)(uintptr_t)(x))
#define G_OBJECT(x) (x)
#define g_debug(...) ((void)0)
#define g_signal_emit(...) ((void)0)
#define g_object_unref(x) ((void)(x))
#define g_object_ref(x) (x)
#define gvc_mixer_stream_set_name(s,v) ((void)(s), (void)(v))
#define gvc_mixer_stream_set_description(...) ((void)0)
#define set_application_id_from_proplist(...) ((void)0)
#define set_icon_name_from_proplist(...) ((void)0)
#define gvc_mixer_stream_set_volume(s,v) ((void)(s), (void)(v))
#define gvc_mixer_stream_set_is_muted(...) ((void)0)
#define gvc_mixer_stream_get_id(x) ((x)->index)
typedef struct { void *items[8]; } GHashTable;
static void *g_hash_table_lookup(GHashTable *t, void *k) { return (uintptr_t)k<8 ? t->items[(uintptr_t)k] : NULL; }
static void g_hash_table_remove(GHashTable *t, void *k) { assert((uintptr_t)k<8); t->items[(uintptr_t)k]=NULL; }
typedef struct { GHashTable *table; unsigned pos; } GHashTableIter;
static void g_hash_table_iter_init(GHashTableIter *it, GHashTable *t) { *it=(GHashTableIter){ .table=t }; }
static gboolean g_hash_table_iter_next(GHashTableIter *it, gpointer *key, gpointer *value) {
    (void)key; while(it->pos<8) { void *v=it->table->items[it->pos++]; if(v) { *value=v; return TRUE; } } return FALSE;
}
#define g_return_val_if_fail(p,v) do { if (!(p)) return (v); } while(0)
#define GVC_IS_MIXER_CONTROL(p) ((p)!=NULL)
#define PROP_PLAYBACK_ACTIVE 0
#define PROP_PLAYBACK_READY 1
static int obj_props[2];
#define g_object_notify_by_pspec(o,p) ((void)(o),(void)(p))
static void g_hash_table_insert(GHashTable *t, void *k, void *v) { t->items[(uintptr_t)k] = v; }
typedef int GvcChannelMap;
typedef struct { int is_corked, is_virtual, is_event_stream, volume_pending; } StreamPrivate;
typedef struct { StreamPrivate *priv; guint index; } GvcMixerStream;
typedef struct { GHashTable *sink_inputs, *source_outputs, *clients; void *pa_context; gboolean playback_active, playback_ready, playback_snapshot_ready, playback_subscribed; int n_outstanding, state; unsigned reconnect_id; } ControlPrivate;
typedef struct { ControlPrivate *priv; } GvcMixerControl;
typedef struct { int event; } Proplist;
typedef struct { guint index, client, sink; const char *name; int channel_map; pa_volume_t volume; int mute, corked; Proplist *proplist; } pa_sink_input_info;
typedef pa_sink_input_info pa_source_output_info;
#define gvc_mixer_source_output_new gvc_mixer_sink_input_new
#define sync_capture_active(c) ((void)(c))
#define set_capture_subscribed(c,v) ((void)(c),(void)(v))
#define invalidate_capture(c) ((void)(c))
static GvcMixerStream pool[8]; static StreamPrivate states[8];
static GvcChannelMap *gvc_channel_map_new_from_pa_channel_map(const int *p) { return (int *)p; }
static GvcMixerStream *gvc_mixer_sink_input_new(void *c, guint index, GvcChannelMap *m) {
    (void)c; (void)m; assert(index < 8); pool[index] = (GvcMixerStream){ .priv=&states[index], .index=index };
    states[index] = (StreamPrivate){ .is_corked=TRUE }; return &pool[index];
}
static pa_volume_t pa_cvolume_max(const pa_volume_t *p) { return *p; }
static gboolean gvc_mixer_stream_is_running(GvcMixerStream *s) { return s->priv->volume_pending; }
static void set_is_event_stream_from_proplist(GvcMixerStream *s, Proplist *p) { s->priv->is_event_stream = p->event; }
static void gvc_mixer_stream_set_is_virtual(GvcMixerStream *s, gboolean v) { s->priv->is_virtual = v; }
static void add_stream(GvcMixerControl *c, GvcMixerStream *s) { (void)c; (void)s; }
static void remove_stream(GvcMixerControl *c, GvcMixerStream *s) { (void)c; (void)s; }
static gboolean gvc_mixer_stream_get_is_corked(GvcMixerStream *s) { return s->priv->is_corked; }
static gboolean gvc_mixer_stream_is_event_stream(GvcMixerStream *s) { return s->priv->is_event_stream; }
static gboolean gvc_mixer_stream_is_virtual(GvcMixerStream *s) { return s->priv->is_virtual; }
#define GVC_MIXER_CONTROL(p) ((GvcMixerControl *)(p))
#define PA_ERR_NOENTITY 1
#define g_warning(...) ((void)0)
typedef struct { int error, state; } pa_context;
typedef struct { int valid; } pa_operation;
typedef void (*InfoCallback)(pa_context *, const pa_sink_input_info *, int, void *);
static InfoCallback list_callback; static int query_failed; static pa_operation operation;
static int pa_context_errno(pa_context *c) { return c->error; }
static void dec_outstanding(GvcMixerControl *c) { c->priv->n_outstanding--; }
static pa_operation *pa_context_get_sink_input_info_list(pa_context *c, InfoCallback cb, void *data) {
    (void)c; (void)data; list_callback=cb; return query_failed ? NULL : &operation;
}
static pa_operation *pa_context_get_sink_input_info(pa_context *c, int index, InfoCallback cb, void *data) {
    (void)c; (void)index; (void)cb; (void)data; return query_failed ? NULL : &operation;
}
static void pa_operation_unref(pa_operation *p) { (void)p; }
enum { PA_CONTEXT_UNCONNECTED, PA_CONTEXT_CONNECTING, PA_CONTEXT_AUTHORIZING,
       PA_CONTEXT_SETTING_NAME, PA_CONTEXT_READY, PA_CONTEXT_FAILED, PA_CONTEXT_TERMINATED };
#define GVC_STATE_FAILED 3
#define RECONNECT_DELAY 5
static int pa_context_get_state(pa_context *c) { return c->state; }
static gboolean idle_reconnect(void *p) { (void)p; return FALSE; }
static guint g_timeout_add_seconds(guint delay, gboolean (*cb)(void *), void *data) { assert(delay==5 && cb && data); return 11; }
static void req_update_sink_input_info(GvcMixerControl *, int);
static void gvc_mixer_control_ready(GvcMixerControl *c) { req_update_sink_input_info(c, -1); }
typedef unsigned pa_subscription_event_type_t;
#define PA_SUBSCRIPTION_EVENT_FACILITY_MASK 15
#define PA_SUBSCRIPTION_EVENT_TYPE_MASK 48
#define PA_SUBSCRIPTION_EVENT_REMOVE 32
#define PA_SUBSCRIPTION_EVENT_SINK 0
#define PA_SUBSCRIPTION_EVENT_SOURCE 1
#define PA_SUBSCRIPTION_EVENT_SINK_INPUT 2
#define PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT 3
#define PA_SUBSCRIPTION_EVENT_CLIENT 5
#define PA_SUBSCRIPTION_EVENT_SERVER 7
#define PA_SUBSCRIPTION_EVENT_CARD 9
#define remove_sink(c,i) ((void)(c),(void)(i))
#define remove_source(c,i) ((void)(c),(void)(i))
#define remove_source_output(c,i) ((void)(c),(void)(i))
#define remove_client(c,i) ((void)(c),(void)(i))
#define remove_card(c,i) ((void)(c),(void)(i))
#define req_update_sink_info(c,i) ((void)(c),(void)(i))
#define req_update_source_info(c,i) ((void)(c),(void)(i))
#define req_update_source_output_info(c,i) ((void)(c),(void)(i))
#define req_update_client_info(c,i) ((void)(c),(void)(i))
#define req_update_server_info(c,i) ((void)(c),(void)(i))
#define req_update_card(c,i) ((void)(c),(void)(i))
/* Object-property leaf only; playback decisions stay in actual callbacks. */
static __attribute__((unused)) void gvc_mixer_stream_set_is_corked(GvcMixerStream *s, gboolean v) { s->priv->is_corked = v; }
"""
main = r"""
int main(void) {
    GHashTable inputs={0}, outputs={0}, clients={0}; ControlPrivate private={ .sink_inputs=&inputs, .source_outputs=&outputs, .clients=&clients };
    GvcMixerControl control={ .priv=&private }; Proplist props={0};
    pa_sink_input_info info={ .index=1, .client=2, .name="fixture", .volume=1, .corked=FALSE, .proplist=&props };
    update_sink_input(&control, &info);
    GvcMixerStream *stream=inputs.items[1]; assert(stream);
    if (stream->priv->is_corked != FALSE) {
        fputs("FAIL: new playing stream discarded server uncorked state\n", stderr); return 1;
    }
    stream->priv->volume_pending=TRUE;
    info.corked=TRUE;
    update_sink_input(&control, &info);
    if (stream->priv->is_corked != TRUE) {
        fputs("FAIL: volume operation hid the server pause transition\n", stderr); return 1;
    }
    assert(!gvc_mixer_control_get_playback_active(&control));
    stream->priv->volume_pending=FALSE; info.corked=FALSE;
    update_sink_input(&control, &info); assert(gvc_mixer_control_get_playback_active(&control));
    info.index=2; update_sink_input(&control, &info);
    info.index=1; info.corked=TRUE; update_sink_input(&control, &info);
    assert(gvc_mixer_control_get_playback_active(&control));
    remove_sink_input(&control, 2); assert(!gvc_mixer_control_get_playback_active(&control));
    props.event=TRUE; info.index=2; info.corked=FALSE; update_sink_input(&control, &info);
    assert(!gvc_mixer_control_get_playback_active(&control));
    props.event=FALSE; info.index=3; info.client=PA_INVALID_INDEX; update_sink_input(&control, &info);
    assert(!gvc_mixer_control_get_playback_active(&control));
    info.index=4; info.client=2; info.mute=TRUE; info.volume=0; update_sink_input(&control, &info);
    assert(gvc_mixer_control_get_playback_active(&control));
    remove_sink_input(&control, 4); assert(!gvc_mixer_control_get_playback_active(&control));
    pa_context current={0}, stale={0}; private.pa_context=&current;
    assert(!gvc_mixer_control_get_playback_ready(&control));
    private.n_outstanding=1;
    _pa_context_get_sink_input_info_cb(&current, NULL, 1, &control);
    assert(private.n_outstanding==0 && !gvc_mixer_control_get_playback_ready(&control));
    req_update_sink_input_info(&control, -1);
    assert(list_callback && !gvc_mixer_control_get_playback_ready(&control));
    list_callback(&stale, NULL, 1, &control);
    assert(!gvc_mixer_control_get_playback_ready(&control));
    list_callback(&current, NULL, -1, &control);
    assert(!gvc_mixer_control_get_playback_ready(&control));
    list_callback(&current, NULL, 1, &control);
    assert(!gvc_mixer_control_get_playback_ready(&control));
    _pa_context_playback_subscribed_cb(&current, TRUE, &control);
    assert(gvc_mixer_control_get_playback_ready(&control));
    _pa_context_playback_subscribed_cb(&current, FALSE, &control);
    assert(!gvc_mixer_control_get_playback_ready(&control));
    _pa_context_playback_subscribed_cb(&stale, TRUE, &control);
    assert(!gvc_mixer_control_get_playback_ready(&control));
    _pa_context_playback_subscribed_cb(&current, TRUE, &control);
    assert(gvc_mixer_control_get_playback_ready(&control));
    current.error=PA_ERR_NOENTITY;
    _pa_context_get_sink_input_info_cb(&current, NULL, -1, &control);
    if(!gvc_mixer_control_get_playback_ready(&control)) {
        fputs("FAIL: normal per-index disappearance invalidated the whole audio snapshot\n",stderr);return 1;
    }
    list_callback(&current,NULL,-1,&control);assert(!gvc_mixer_control_get_playback_ready(&control));
    current.error=0;list_callback(&current,NULL,1,&control);assert(gvc_mixer_control_get_playback_ready(&control));
    query_failed=TRUE; req_update_sink_input_info(&control, -1);
    assert(!gvc_mixer_control_get_playback_ready(&control));
    query_failed=FALSE; req_update_sink_input_info(&control, -1);
    list_callback(&current, NULL, 1, &control);
    assert(gvc_mixer_control_get_playback_ready(&control));
    /* Stale per-index replies must not change current-generation audio. */
    info.index=4; info.corked=FALSE; info.client=2;
    _pa_context_get_sink_input_info_cb(&stale, &info, 0, &control);
    assert(!gvc_mixer_control_get_playback_active(&control));
    req_update_sink_input_info(&control, 4); /* Exercise the live per-index path too. */
    set_playback_ready(&control, TRUE); current.state=PA_CONTEXT_FAILED;
    _pa_context_state_cb(&current, &control);
    if (gvc_mixer_control_get_playback_ready(&control)) {
        fputs("FAIL: failed audio server retained authoritative readiness\n", stderr); return 1;
    }
    _pa_context_playback_subscribed_cb(&current, TRUE, &control);
    set_playback_ready(&control, TRUE); stale.state=PA_CONTEXT_FAILED;
    _pa_context_state_cb(&stale, &control);
    assert(gvc_mixer_control_get_playback_ready(&control));
    current.state=PA_CONTEXT_TERMINATED; _pa_context_state_cb(&current, &control);
    assert(!gvc_mixer_control_get_playback_ready(&control));
    update_sink_input(&control, &info); assert(inputs.items[4]);
    _pa_context_subscribe_cb(&stale, PA_SUBSCRIPTION_EVENT_SINK_INPUT|PA_SUBSCRIPTION_EVENT_REMOVE, 4, &control);
    if (!inputs.items[4]) {
        fputs("FAIL: stale subscription removed a current-generation player\n", stderr); return 1;
    }
    _pa_context_subscribe_cb(&current, PA_SUBSCRIPTION_EVENT_SINK_INPUT|PA_SUBSCRIPTION_EVENT_REMOVE, 4, &control);
    assert(!inputs.items[4] && !gvc_mixer_control_get_playback_active(&control));
    pa_source_output_info capture={ .index=1, .client=2, .name="capture", .volume=1, .corked=FALSE, .proplist=&props };
    update_source_output(&control,&capture);
    if(((GvcMixerStream *)outputs.items[1])->priv->is_corked != FALSE) {
        fputs("FAIL: capture update discarded server uncorked state\n",stderr);return 1;
    }
    puts("Playback, capture corked state, enumeration, volume race and stale callback cases pass");
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="gvc-playback-") as tmp:
    target = Path(tmp) / "callbacks.c"
    target.write_text(preamble + "\n".join(function(source, n) for n in ("sync_playback_active", "gvc_mixer_control_get_playback_active", "set_playback_ready", "gvc_mixer_control_get_playback_ready", "_pa_context_playback_subscribed_cb", "update_sink_input", "update_source_output", "remove_sink_input", "_pa_context_get_sink_input_info_cb", "_pa_context_get_sink_input_list_cb", "req_update_sink_input_info", "_pa_context_state_cb", "_pa_context_subscribe_cb")) + main)
    exe = Path(tmp) / "callbacks"
    subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", str(target), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
