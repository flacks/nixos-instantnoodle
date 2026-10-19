#!/usr/bin/env python3
"""Exercise the actual GeoClue on_client_created timeout boundary with a fake proxy."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "libgeoclue/gclue-simple.c").read_text()
start = source.index("static void\non_client_created (")
end = source.index("\n/* We use the portal", start)
actual = source[start:end]
prefix = r'''
#include <gio/gio.h>
#include <assert.h>
typedef GObject GClueClient;
typedef struct {
    GClueClient *client;
    GTask *task;
    guint distance_threshold, time_threshold;
} GClueSimplePrivate;
typedef struct { GObject parent; GClueSimplePrivate *priv; } GClueSimple;
typedef struct { GObjectClass parent; } GClueSimpleClass;
G_DEFINE_TYPE(GClueSimple, fixture_simple, G_TYPE_OBJECT)
static void fixture_simple_init(GClueSimple *self) { self->priv = g_new0(GClueSimplePrivate, 1); }
static void fixture_simple_class_init(GClueSimpleClass *klass) { }
static int initial_timeout, timeout_now, submitted_timeout, submits, connects;
static guint distance, interval;
static gboolean fail_create;
static GTask *submitted_task;
static GCancellable *submitted_cancel;
static gboolean callback_done, callback_success;
static void on_client_started(GObject *o, GAsyncResult *r, gpointer u) { }
static void on_location_updated(void) { }
static GClueClient *gclue_client_proxy_create_full_finish(GAsyncResult *r, GError **error) {
    if (fail_create) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "fixture creation failure");
        return NULL;
    }
    timeout_now = initial_timeout;
    return g_object_new(G_TYPE_OBJECT, NULL);
}
static void gclue_client_set_distance_threshold(GClueClient *c, guint x) { distance = x; }
static void gclue_client_set_time_threshold(GClueClient *c, guint x) { interval = x; }
static int fixture_get_default_timeout(gpointer p) { return timeout_now; }
static void fixture_set_default_timeout(gpointer p, int t) { timeout_now = t; }
#undef G_DBUS_PROXY
#define G_DBUS_PROXY(x) (x)
#define g_dbus_proxy_get_default_timeout fixture_get_default_timeout
#define g_dbus_proxy_set_default_timeout fixture_set_default_timeout
#undef g_signal_connect_object
#define g_signal_connect_object(...) (++connects)
static void gclue_client_call_start(GClueClient *c, GCancellable *cancel, GAsyncReadyCallback cb, gpointer task) {
    assert(cb == on_client_started);
    submits++;
    submitted_timeout = timeout_now;
    submitted_task = task;
    submitted_cancel = cancel;
}
static void task_done(GObject *source, GAsyncResult *result, gpointer unused) {
    GError *error = NULL;
    callback_success = g_task_propagate_boolean(G_TASK(result), &error);
    if (!callback_success) {
        assert(error && error->domain == G_IO_ERROR && error->code == G_IO_ERROR_FAILED);
        g_clear_error(&error);
    }
    callback_done = TRUE;
}
'''
suffix = r'''
int main(void) {
    for (int variant = 0; variant < 4; variant++) {
        GClueSimple *simple = g_object_new(fixture_simple_get_type(), NULL);
        GCancellable *cancel = g_cancellable_new();
        fail_create = variant == 3;
        initial_timeout = variant == 1 ? 4321 : -1;
        simple->priv->distance_threshold = variant == 2 ? 7 : 0;
        simple->priv->time_threshold = variant == 2 ? 8 : 0;
        submits = connects = distance = interval = 0;
        callback_done = callback_success = FALSE;
        submitted_task = NULL;
        submitted_cancel = NULL;
        GTask *task = g_task_new(simple, cancel, task_done, NULL);
        on_client_created(NULL, NULL, task);
        if (fail_create) {
            assert(!submits && !connects && !simple->priv->client && !simple->priv->task);
        } else {
            assert(submits == 1 && connects == 1);
            assert(submitted_timeout == 310000);
            assert(timeout_now == initial_timeout);
            assert(submitted_cancel == cancel && submitted_task == simple->priv->task);
            assert(distance == simple->priv->distance_threshold);
            assert(interval == simple->priv->time_threshold);
            g_task_return_boolean(submitted_task, TRUE);
            g_object_unref(submitted_task);
        }
        while (!callback_done) g_main_context_iteration(NULL, TRUE);
        assert(callback_success == !fail_create);
        assert(simple->priv->task == NULL);
        g_clear_object(&simple->priv->client);
        g_free(simple->priv);
        g_object_unref(simple);
        g_object_unref(cancel);
    }
    g_print("PASS: 4 actual Client.Start timeout, restoration, forwarding and creation-error cases\n");
    return 0;
}
'''
with tempfile.TemporaryDirectory(dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm")) as directory:
    path = Path(directory)
    (path / "test.c").write_text(prefix + actual + suffix)
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + ["-Werror=implicit-function-declaration", str(path / "test.c"), "-o", str(path / "test")] + flags, check=True)
    subprocess.run([str(path / "test")], env=dict(os.environ, G_DEBUG="fatal-warnings"), check=True)
