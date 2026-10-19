#!/usr/bin/env python3
"""Exercise production udev ingestion against removed/reused network links."""

import os
from pathlib import Path
import resource
import shlex
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "src/mm-base-manager.c").read_text()


def function(name, result):
    start = source.index(name + " (")
    end = source.index("\n}\n", start) + 3
    return "static " + result + "\n" + source[start:end]


prefix = r"""
#include <glib-object.h>
#include <glib/gstdio.h>
typedef GObject GUdevDevice;
typedef GObject MMKernelDevice;
G_DEFINE_AUTOPTR_CLEANUP_FUNC (MMKernelDevice, g_object_unref)
typedef struct { gpointer udev; } ManagerPrivate;
typedef struct { ManagerPrivate *priv; } MMBaseManager;
typedef struct {
    const gchar *subsystem, *name;
    gchar *path;
    guint64 event_index;
    guint live_index, added, removed;
    gboolean disappear_during_wrap;
} Fixture;
static Fixture *current;
static const gchar *g_udev_device_get_subsystem (GUdevDevice *d) { (void)d; return current->subsystem; }
static const gchar *g_udev_device_get_name (GUdevDevice *d) { (void)d; return current->name; }
static const gchar *g_udev_device_get_sysfs_path (GUdevDevice *d) { (void)d; return current->path; }
static guint64 g_udev_device_get_property_as_uint64 (GUdevDevice *d, const gchar *key)
{ (void)d; g_assert_cmpstr (key, ==, "IFINDEX"); return current->event_index; }
static guint fixture_if_nametoindex (const gchar *name)
{ g_assert_cmpstr (name, ==, current->name); return current->live_index; }
#define if_nametoindex fixture_if_nametoindex
#define mm_obj_dbg(...) ((void)0)
static MMKernelDevice *mm_kernel_device_udev_new (gpointer udev, GUdevDevice *d)
{
    (void)udev; (void)d;
    /* The link can disappear while the real wrapper reads lower_* sysfs. */
    if (current->disappear_during_wrap) g_assert_cmpint (g_rmdir (current->path), ==, 0);
    return g_object_new (G_TYPE_OBJECT, NULL);
}
static void device_added (MMBaseManager *m, MMKernelDevice *d, gboolean hot, gboolean scan)
{ (void)m; (void)d; (void)hot; (void)scan; current->added++; }
static void device_removed (MMBaseManager *m, const gchar *subsystem, const gchar *name)
{ (void)m; (void)subsystem; (void)name; current->removed++; }
typedef struct { MMBaseManager *self; GUdevDevice *device; gboolean manual_scan; } StartDeviceAdded;
"""
tests = r"""
static void check (gconstpointer data)
{
    const gchar *scenario = data;
    Fixture f = { .subsystem = "net", .name = "qmapmux1.0", .event_index = 123, .live_index = 123 };
    ManagerPrivate priv = { 0 };
    MMBaseManager manager = { .priv = &priv };
    GUdevDevice *device = g_object_new (G_TYPE_OBJECT, NULL);
    g_autoptr(GError) error = NULL;
    gboolean scan = g_str_has_prefix (scenario, "scan-");
    gboolean stale = strstr (scenario, "removed") || strstr (scenario, "reused") || strstr (scenario, "race");
    const gchar *action = g_str_has_prefix (scenario, "change") ? "change" :
                          g_str_has_prefix (scenario, "move") ? "move" :
                          g_str_has_prefix (scenario, "remove-") ? "remove" : "add";
    current = &f;
    f.path = g_dir_make_tmp ("mm-udev-event-XXXXXX", &error);
    g_assert_no_error (error);
    if (strstr (scenario, "removed")) g_assert_cmpint (g_rmdir (f.path), ==, 0);
    if (strstr (scenario, "reused")) f.live_index++;
    if (strstr (scenario, "race")) f.disappear_during_wrap = TRUE;
    if (scan) {
        StartDeviceAdded *ctx = g_slice_new0 (StartDeviceAdded);
        /* Only ref/unref ownership needs a real GObject for the scan's manager. */
        ctx->self = (MMBaseManager *)g_object_new (G_TYPE_OBJECT, NULL);
        ctx->device = g_object_ref (device);
        g_assert_false (start_device_added_idle (ctx));
    } else {
        handle_uevent (&manager, action, device);
    }
    g_assert_cmpuint (f.added, ==, stale || g_str_equal (action, "remove") ? 0 : 1);
    g_assert_cmpuint (f.removed, ==, g_str_equal (action, "remove") ? 1 : 0);
    if (g_file_test (f.path, G_FILE_TEST_IS_DIR)) g_assert_cmpint (g_rmdir (f.path), ==, 0);
    g_free (f.path);
    g_object_unref (device);
}
int main (int argc, char **argv)
{
    const gchar *cases[] = { "add-removed", "change-removed", "move-removed", "add-reused",
                            "add-race", "add-live", "remove-removed", "scan-removed",
                            "scan-reused", "scan-race", "scan-live" };
    g_test_init (&argc, &argv, NULL);
    for (guint i = 0; i < G_N_ELEMENTS (cases); i++) {
        g_autofree gchar *name = g_strdup_printf ("/udev/%s", cases[i]);
        g_test_add_data_func (name, cases[i], check);
    }
    return g_test_run ();
}
"""
# The scan callback only needs a manager for device_added(). Use the real
# refcounted object as its opaque manager while keeping the udev client external.
scan = function("start_device_added_idle", "gboolean")
scan = scan.replace("ctx->self->priv->udev", "NULL")
helper = (function("udev_device_is_current", "gboolean")
          if "udev_device_is_current (" in source else "")
program = prefix + helper + function("handle_uevent", "void") + scan + tests
flags = shlex.split(subprocess.check_output(
    ["pkg-config", "--cflags", "--libs", "gobject-2.0"], text=True))
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
with tempfile.TemporaryDirectory(prefix="mm-udev-stale-", dir=os.getenv("TMPDIR", "/tmp")) as directory:
    program_path, executable = Path(directory) / "test.c", Path(directory) / "test"
    program_path.write_text(program)
    subprocess.run([*shlex.split(os.getenv("CC", "cc")), "-std=c11", "-Wall", "-Wextra",
                    "-Werror", "-Wno-unused-function", str(program_path), "-o", str(executable),
                    *flags], check=True)
    subprocess.run([str(executable)], check=True)
