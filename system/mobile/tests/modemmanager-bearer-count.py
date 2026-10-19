#!/usr/bin/env python3
"""Exercise production bearer counting without a modem or sleep request."""

import os
from pathlib import Path
import re
import resource
import shlex
import subprocess
import sys
import tempfile

root = Path(sys.argv[1])
source = (root / "src/mm-iface-modem.c").read_text()
header = (root / "src/mm-iface-modem.h").read_text()
bearer_header = (root / "src/mm-base-bearer.h").read_text()


def declaration(text, name):
    start = text.index(name + " (")
    end = text.index("\n}\n", start) + 3
    return text[start:end]


context = re.search(r"typedef struct \{[^}]*\} CountBearersContext;", source)[0]
flags = re.search(r"typedef enum \{[^}]*\} MMIfaceModemCountBearersFlags;", header)[0]
statuses = re.search(r"typedef enum \{[^}]*\} MMBearerStatus;", bearer_header)[0]

prefix = r"""
#include <glib-object.h>
typedef GObject MMBearerList;
G_DEFINE_AUTOPTR_CLEANUP_FUNC (MMBearerList, g_object_unref)
typedef struct { GObject *list; } MMIfaceModem;
#define MM_IFACE_MODEM_BEARER_LIST "bearer-list"
#define MM_CORE_ERROR (g_quark_from_static_string ("fixture-core-error"))
#define MM_CORE_ERROR_FAILED 1
"""
boundaries = r"""
typedef struct { MMBearerStatus status; gboolean multiplexed; } MMBaseBearer;
typedef void (*MMBearerListForeachFunc) (MMBaseBearer *, gpointer);
typedef struct {
    guint max_active, max_multiplexed;
    MMBaseBearer bearers[6];
    guint length;
} Fixture;
#define MM_BASE_BEARER(bearer) (bearer)
#define MM_GDBUS_BEARER(bearer) (bearer)
static MMBearerStatus mm_base_bearer_get_status (MMBaseBearer *b) { return b->status; }
static gboolean mm_gdbus_bearer_get_multiplexed (MMBaseBearer *b) { return b->multiplexed; }
static Fixture *fixture (MMBearerList *list) { return g_object_get_data (list, "fixture"); }
static guint mm_bearer_list_get_max_active (MMBearerList *list) { return fixture (list)->max_active; }
static guint mm_bearer_list_get_max_active_multiplexed (MMBearerList *list) { return fixture (list)->max_multiplexed; }
static void mm_bearer_list_foreach (MMBearerList *list, MMBearerListForeachFunc callback, gpointer data)
{
    Fixture *f = fixture (list);
    for (guint i = 0; i < f->length; i++) callback (&f->bearers[i], data);
}
static void fixture_get_list (MMIfaceModem *self, const char *name, MMBearerList **list, gpointer end)
{
    g_assert_cmpstr (name, ==, MM_IFACE_MODEM_BEARER_LIST);
    g_assert_null (end);
    *list = self->list ? g_object_ref (self->list) : NULL;
}
#define g_object_get fixture_get_list
"""
tests = r"""
static void check_count (guint flags, guint expected, gboolean want_max)
{
    Fixture f = {
        .max_active = 1, .max_multiplexed = 254, .length = 5,
        .bearers = {
            { MM_BEARER_STATUS_CONNECTED, TRUE },
            { MM_BEARER_STATUS_CONNECTED, TRUE },
            { MM_BEARER_STATUS_CONNECTING, FALSE },
            { MM_BEARER_STATUS_DISCONNECTED, FALSE },
            { MM_BEARER_STATUS_DISCONNECTING, FALSE },
        },
    };
    MMIfaceModem modem = { .list = g_object_new (G_TYPE_OBJECT, NULL) };
    g_autoptr(GError) error = NULL;
    guint current = 99, maximum = 99;
    g_object_set_data (modem.list, "fixture", &f);
    g_assert_true (mm_iface_modem_count_bearers (&modem, flags, &current,
                                               want_max ? &maximum : NULL, &error));
    g_assert_no_error (error);
    g_assert_cmpuint (current, ==, expected);
    if (want_max && (flags & MM_IFACE_MODEM_COUNT_BEARERS_FLAG_MULTIPLEXED))
        g_assert_cmpuint (maximum, ==, 254);
    g_assert_cmpuint (G_OBJECT (modem.list)->ref_count, ==, 1);
    g_object_unref (modem.list);
}
static void active (void) { check_count (MM_IFACE_MODEM_COUNT_BEARERS_FLAG_ACTIVE, 3, FALSE); }
static void connected (void) { check_count (MM_IFACE_MODEM_COUNT_BEARERS_FLAG_CONNECTED, 2, FALSE); }
static void all (void) { check_count (0, 5, FALSE); }
static void multiplexed (void) { check_count (MM_IFACE_MODEM_COUNT_BEARERS_FLAG_MULTIPLEXED, 2, TRUE); }
static void combined (void) {
    check_count (MM_IFACE_MODEM_COUNT_BEARERS_FLAG_MULTIPLEXED |
                 MM_IFACE_MODEM_COUNT_BEARERS_FLAG_ACTIVE, 2, TRUE);
}
static void ordinary (void)
{
    Fixture f = { .max_active = 1, .length = 1,
                  .bearers = { { MM_BEARER_STATUS_CONNECTED, FALSE } } };
    MMIfaceModem modem = { .list = g_object_new (G_TYPE_OBJECT, NULL) };
    guint current, maximum;
    g_object_set_data (modem.list, "fixture", &f);
    g_assert_true (mm_iface_modem_count_bearers (&modem, MM_IFACE_MODEM_COUNT_BEARERS_FLAG_ACTIVE,
                                               &current, &maximum, NULL));
    g_assert_cmpuint (current, ==, 1);
    g_assert_cmpuint (maximum, ==, 1);
    f.length = 0;
    g_assert_true (mm_iface_modem_count_bearers (&modem, 0, &current, NULL, NULL));
    g_assert_cmpuint (current, ==, 0);
    g_object_unref (modem.list);
}
static void missing_list (void)
{
    MMIfaceModem modem = { 0 };
    g_autoptr(GError) error = NULL;
    guint current = 99, maximum = 99;
    g_assert_false (mm_iface_modem_count_bearers (&modem, 0, &current, &maximum, &error));
    g_assert_error (error, MM_CORE_ERROR, MM_CORE_ERROR_FAILED);
    g_assert_cmpuint (current, ==, 99);
    g_assert_cmpuint (maximum, ==, 99);
}
static void multiplex_limit (void)
{
    if (g_test_subprocess ()) {
        Fixture f = { .max_active = 1, .max_multiplexed = 1, .length = 2,
                      .bearers = { { MM_BEARER_STATUS_CONNECTED, TRUE },
                                   { MM_BEARER_STATUS_CONNECTED, TRUE } } };
        MMIfaceModem modem = { .list = g_object_new (G_TYPE_OBJECT, NULL) };
        g_object_set_data (modem.list, "fixture", &f);
        mm_iface_modem_count_bearers (&modem, MM_IFACE_MODEM_COUNT_BEARERS_FLAG_MULTIPLEXED,
                                      NULL, NULL, NULL);
        g_object_unref (modem.list);
        return;
    }
    g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
    g_test_trap_assert_failed ();
    g_test_trap_assert_stderr ("*max >= ctx.count*");
}
int main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    g_test_add_func ("/bearers/active-with-multiplexed", active);
    g_test_add_func ("/bearers/connected-with-multiplexed", connected);
    g_test_add_func ("/bearers/all-created", all);
    g_test_add_func ("/bearers/multiplexed-limit", multiplexed);
    g_test_add_func ("/bearers/combined-flags", combined);
    g_test_add_func ("/bearers/ordinary-and-empty", ordinary);
    g_test_add_func ("/bearers/missing-list", missing_list);
    g_test_add_func ("/bearers/multiplexed-invariant-retained", multiplex_limit);
    return g_test_run ();
}
"""
program = (prefix + flags + "\n" + statuses + boundaries + context + "\nstatic void\n" +
           declaration(source, "bearer_count") + "\ngboolean\n" +
           declaration(source, "mm_iface_modem_count_bearers") + tests)
compiler_flags = shlex.split(subprocess.check_output(
    ["pkg-config", "--cflags", "--libs", "gobject-2.0"], text=True))
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
with tempfile.TemporaryDirectory(prefix="mm-bearer-count-", dir=os.getenv("TMPDIR", "/tmp")) as directory:
    source_file = Path(directory) / "test.c"
    executable = Path(directory) / "test"
    source_file.write_text(program)
    subprocess.run([*shlex.split(os.getenv("CC", "cc")), "-std=c11", "-Wall", "-Wextra",
                    "-Werror", str(source_file), "-o", str(executable), *compiler_flags], check=True)
    subprocess.run([str(executable)], check=True)
