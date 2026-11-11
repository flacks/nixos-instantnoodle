#!/usr/bin/env python3
"""Exercise the real retry callbacks across synchronous PulseAudio failures."""

import os
import re
import shlex
import subprocess
import sys
from pathlib import Path

source = Path(sys.argv[1]).read_text()
functions = []
names = ("idle_reconnect", "_pa_context_state_cb")
if "static void\nset_playback_ready (" in source:
    names = ("set_playback_ready", *names)
for name in names:
    match = re.search(r"static (?:gboolean|void)\n" + name + r" \(", source)
    if match is None:
        raise RuntimeError("Missing callback: " + name)
    end = source.index("\n}", match.start()) + 2
    functions.append(source[match.start() : end])

preamble = r"""
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
typedef void *gpointer;
typedef int gboolean;
#define FALSE 0
#define GVC_MIXER_CONTROL(p) ((GvcMixerControl *)(p))
#define g_return_val_if_fail(p, v) do { if (!(p)) return (v); } while (0)
#define g_debug(...) ((void)0)
#define g_signal_emit(...) ((void)0)
#define g_object_notify_by_pspec(...) ((void)0)
#define RECONNECT_DELAY 5
#define STATE_CHANGED 0
#define GVC_STATE_FAILED 3
#define remove_sink NULL
#define remove_source NULL
#define remove_sink_input NULL
#define remove_source_output NULL
#define remove_card NULL
#define remove_client NULL
#define remove_all_items(...) ((void)0)
enum { PA_CONTEXT_UNCONNECTED, PA_CONTEXT_CONNECTING, PA_CONTEXT_AUTHORIZING,
       PA_CONTEXT_SETTING_NAME, PA_CONTEXT_READY, PA_CONTEXT_FAILED,
       PA_CONTEXT_TERMINATED };
typedef struct { int state; } pa_context;
typedef struct {
    unsigned reconnect_id, server_protocol_version;
    gboolean playback_ready, playback_snapshot_ready, playback_subscribed;
    int state;
    pa_context *pa_context;
} GvcMixerControlPrivate;
typedef struct { GvcMixerControlPrivate *priv; } GvcMixerControl;
static int sync_failure;
static unsigned next_source = 40, schedules, ready_count;
static pa_context replacement;
static void _pa_context_state_cb(pa_context *, void *);
static int pa_context_get_state(pa_context *context) { return context->state; }
static void pa_context_unref(pa_context *context) { (void)context; }
static void gvc_mixer_new_pa_context(GvcMixerControl *control) {
    replacement.state = PA_CONTEXT_UNCONNECTED;
    control->priv->pa_context = &replacement;
}
static void gvc_mixer_control_ready(GvcMixerControl *control) {
    (void)control;
    ready_count++;
}
static unsigned g_timeout_add_seconds(unsigned delay, gboolean (*cb)(void *), void *data) {
    assert(delay == RECONNECT_DELAY && cb && data);
    schedules++;
    return ++next_source;
}
static int gvc_mixer_control_open(GvcMixerControl *control) {
    if (sync_failure) {
        control->priv->pa_context->state = PA_CONTEXT_FAILED;
        _pa_context_state_cb(control->priv->pa_context, control);
        return -1;
    }
    control->priv->pa_context->state = PA_CONTEXT_CONNECTING;
    return 0;
}
"""
main = r"""
int main(void) {
    GvcMixerControlPrivate private = { .pa_context = &replacement };
    GvcMixerControl control = { .priv = &private };
    replacement.state = PA_CONTEXT_FAILED;
    _pa_context_state_cb(&replacement, &control);
    assert(schedules == 1 && private.reconnect_id);
    sync_failure = 1;
    for (unsigned retry = 0; retry < 3; retry++) {
        unsigned previous = private.reconnect_id;
        unsigned count = schedules;
        assert(idle_reconnect(&control) == FALSE);
        if (!private.reconnect_id || private.reconnect_id == previous || schedules != count + 1) {
            fprintf(stderr, "Lost retry after synchronous connection failure\n");
            return 1;
        }
        _pa_context_state_cb(&replacement, &control);
        assert(schedules == count + 1); /* Repeated failure cannot duplicate it. */
    }
    sync_failure = 0;
    unsigned count = schedules;
    assert(idle_reconnect(&control) == FALSE);
    assert(!private.reconnect_id && schedules == count);
    replacement.state = PA_CONTEXT_FAILED; /* Also retain asynchronous retry. */
    _pa_context_state_cb(&replacement, &control);
    assert(private.reconnect_id && schedules == count + 1);
    assert(idle_reconnect(&control) == FALSE);
    replacement.state = PA_CONTEXT_READY;
    _pa_context_state_cb(&replacement, &control);
    assert(ready_count == 1 && !private.reconnect_id);
    puts("Synchronous and asynchronous retry recovery pass");
    return 0;
}
"""
path = Path("gvc-reconnect-test.c")
path.write_text(preamble + "\n".join(functions) + main)
subprocess.run(
    [
        *shlex.split(os.environ.get("CC", "cc")),
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        str(path),
        "-o",
        "gvc-reconnect-test",
    ],
    check=True,
)
subprocess.run(["./gvc-reconnect-test"], check=True, timeout=10)
