#!/usr/bin/env python3
"""Run actual manager resume functions with real GIO cancellation and task objects.

Device discovery/synchronization is stubbed; this tests token lifetime and scan
ordering, not PolicyKit, D-Bus or hardware. A complete package build and a live
resume check remain necessary. Run inside a shell with cc, pkg-config and gio-2.0.
Use --baseline to demonstrate the regression without the authorization patch.
"""

import argparse
from pathlib import Path
import shlex
import resource
import shutil
import subprocess
import tempfile


def function(source, name):
    start = source.index("\n" + name + " (") + 1
    opening = source.index("{", start)
    depth, end = 1, opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return "void\n" + source[start:end] + "\n"


STUBS = r'''
#include <gio/gio.h>
typedef GObject MMBaseModem;
typedef struct {
    GCancellable *authp_cancellable;
    gboolean auto_scan;
    gpointer qrtr_bus_watcher;
    GHashTable *devices;
} MMBaseManagerPrivate;
typedef struct { MMBaseManagerPrivate *priv; } MMBaseManager;
#define MM_IS_BASE_MANAGER(p) ((p) != NULL)
#define MM_DEVICE(p) (p)
#define MM_BASE_MODEM_OPERATION_LOCK_REQUIRED 1
#define mm_obj_dbg(...) ((void)0)
static MMBaseManager *current;
static guint scans, initial_events, rescans, syncs;
static gboolean no_udev;
static void assert_authorization_ready(void) {
    g_assert_false(g_cancellable_is_cancelled(current->priv->authp_cancellable));
}
static void process_initial_kernel_events(MMBaseManager *self) {
    (void)self; assert_authorization_ready(); initial_events++;
}
#if defined WITH_UDEV
static gboolean mm_context_get_test_no_udev(void) { return no_udev; }
static void process_scan(MMBaseManager *self, gboolean manual) {
    (void)self; (void)manual; assert_authorization_ready(); scans++;
}
#endif
#if defined WITH_QRTR
static void mm_qrtr_bus_watcher_rescan(gpointer watcher) {
    (void)watcher; assert_authorization_ready(); rescans++;
}
#endif
static MMBaseModem *mm_device_peek_modem(gpointer device) { return device; }
static void base_modem_sync_ready(GObject *o, GAsyncResult *r, gpointer p) {
    (void)o; (void)r; (void)p;
}
static void mm_base_modem_sync(MMBaseModem *modem, int lock,
                               GAsyncReadyCallback callback, gpointer data) {
    (void)modem; (void)lock; (void)callback; (void)data;
    assert_authorization_ready(); syncs++;
}
'''

CASES = r'''
static void cancelled_task(GTask *task) {
    g_autoptr(GError) error = NULL;
    g_assert_false(g_task_propagate_boolean(task, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
}
static void successful_task(GCancellable *cancellable) {
    g_autoptr(GTask) task = g_task_new(NULL, cancellable, NULL, NULL);
    g_autoptr(GError) error = NULL;
    g_task_return_boolean(task, TRUE);
    g_assert_true(g_task_propagate_boolean(task, &error));
    g_assert_no_error(error);
}
static void resume(gboolean quick, gboolean manual) {
    scans = initial_events = rescans = syncs = 0;
    if (quick) mm_base_manager_sync(current);
    else mm_base_manager_start(current, manual);
    if (quick) {
        g_assert_cmpuint(syncs, ==, g_hash_table_size(current->priv->devices));
        g_assert_cmpuint(scans + initial_events + rescans, ==, 0);
    } else if (!current->priv->auto_scan && !manual) {
        g_assert_cmpuint(initial_events, ==, 1);
        g_assert_cmpuint(scans + rescans + syncs, ==, 0);
    } else {
#if defined WITH_QRTR
        g_assert_cmpuint(rescans, ==, 1);
#else
        g_assert_cmpuint(rescans, ==, 0);
#endif
#if defined WITH_UDEV
        g_assert_cmpuint(scans, ==, no_udev ? 0 : 1);
#else
        g_assert_cmpuint(scans, ==, 0);
#endif
        g_assert_cmpuint(initial_events + syncs, ==, 0);
    }
}
static void lifetime(gconstpointer data) {
    guint mode = GPOINTER_TO_UINT(data);
    gboolean quick = mode & 1, manual = mode & 2;
    MMBaseManagerPrivate priv = { .auto_scan = !!(mode & 4) };
    MMBaseManager manager = { .priv = &priv };
    g_autoptr(GObject) device = g_object_new(G_TYPE_OBJECT, NULL);
    current = &manager;
    no_udev = !!(mode & 8);
    priv.authp_cancellable = g_cancellable_new();
    priv.qrtr_bus_watcher = &manager;
    priv.devices = g_hash_table_new(g_direct_hash, g_direct_equal);
    if (!(mode & 16)) g_hash_table_insert(priv.devices, device, device);

    /* Initial and repeated starts must retain live pending requests. */
    g_autoptr(GCancellable) initial = g_object_ref(priv.authp_cancellable);
    g_autoptr(GTask) pending = g_task_new(NULL, initial, NULL, NULL);
    resume(quick, manual);
    resume(quick, manual);
    g_assert_true(initial == priv.authp_cancellable);
    g_task_return_boolean(pending, TRUE);
    g_assert_true(g_task_propagate_boolean(pending, NULL));

    for (guint cycle = 0; cycle < 4; cycle++) {
        GCancellable *old = g_object_ref(priv.authp_cancellable);
        g_autoptr(GTask) in_flight = g_task_new(NULL, old, NULL, NULL);
        g_autoptr(GTask) completed = g_task_new(NULL, old, NULL, NULL);
        g_task_return_boolean(completed, TRUE);
        /* This is the cancellation boundary used by manager cleanup. */
        g_cancellable_cancel(old);
        g_assert_true(g_cancellable_is_cancelled(priv.authp_cancellable));
        resume(quick, manual);
        g_assert_true(old != priv.authp_cancellable);
        g_assert_true(g_cancellable_is_cancelled(old));
        g_assert_false(g_cancellable_is_cancelled(priv.authp_cancellable));
        g_task_return_boolean(in_flight, TRUE);
        cancelled_task(in_flight);
        cancelled_task(completed);
        successful_task(priv.authp_cancellable);
        GCancellable *live = priv.authp_cancellable;
        resume(quick, manual);
        g_assert_true(live == priv.authp_cancellable);
        g_object_unref(old);
    }

    /* GTask completion releases its final references through the main context. */
    while (g_main_context_iteration(NULL, FALSE)) {}

    /* Without pending requests, replacing the manager reference releases it. */
    gpointer old_weak = priv.authp_cancellable;
    g_object_add_weak_pointer(G_OBJECT(old_weak), &old_weak);
    g_cancellable_cancel(priv.authp_cancellable);
    resume(quick, manual);
    g_assert_null(old_weak);
    g_clear_object(&priv.authp_cancellable);
    g_hash_table_unref(priv.devices);
}
int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    for (guint mode = 0; mode < 32; mode++) {
        g_autofree gchar *name = g_strdup_printf("/manager/resume/%u", mode);
        g_test_add_data_func(name, GUINT_TO_POINTER(mode), lifetime);
    }
    return g_test_run();
}
'''


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--scratch", type=Path, default=Path("/dev/shm"))
    parser.add_argument("--baseline", action="store_true")
    args = parser.parse_args()
    patches = Path(__file__).resolve().parents[1] / "oneplus8/patches"
    flags = shlex.split(subprocess.check_output(
        ["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
    with tempfile.TemporaryDirectory(prefix="mm-auth-", dir=args.scratch) as scratch:
        root = Path(scratch)
        (root / "src").mkdir()
        for name in ("mm-base-manager.c", "mm-qrtr-bus-watcher.c", "mm-qrtr-bus-watcher.h"):
            shutil.copyfile(args.source / "src" / name, root / "src" / name)
        names = ["modemmanager-qrtr-resume-rescan.patch"]
        if not args.baseline:
            names.append("modemmanager-resume-authorization.patch")
        for name in names:
            subprocess.run(["patch", "--batch", "--fuzz=0", "-p1", "-i", str(patches / name)],
                           cwd=root, check=True)
        source = (root / "src/mm-base-manager.c").read_text()
        functions = ""
        if not args.baseline:
            functions += function(source, "ensure_authp_cancellable")
        functions += function(source, "mm_base_manager_start")
        functions += function(source, "mm_base_manager_sync")
        harness = root / "test.c"
        harness.write_text(STUBS + functions + CASES)
        for defines in ([], ["-DWITH_UDEV"], ["-DWITH_QRTR"], ["-DWITH_UDEV", "-DWITH_QRTR"]):
            binary = root / "test"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", *defines,
                            str(harness), *flags, "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
