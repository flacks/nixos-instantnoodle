#!/usr/bin/env python3
"""Check the production retry policy for a physically detected, slow-starting SIM."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "src/mm-iface-modem.c").read_text()
constants = "\n".join(
    re.findall(
        r"^#define (?:MAX_UNLOCK_REQUIRED_RETRIES_\w+|UNLOAD_REQUIRED_RETRY_TIMEOUT_SECS)\s+\d+",
        source,
        re.M,
    )
)
start = source.index("load_unlock_required_max_retries (")
end = source.index("\n}\n", start) + 3
function = "static guint\n" + source[start:end]
prefix = r"""
#include <glib-object.h>
typedef GObject MMBaseSim;
G_DEFINE_AUTOPTR_CLEANUP_FUNC (MMBaseSim, g_object_unref)
typedef struct { GObject *sim; } MMIfaceModem;
#define MM_IFACE_MODEM_SIM "sim"
/* Replace only the interface property accessor; use real object references. */
static void
fixture_get_sim (MMIfaceModem *self, const gchar *name,
                 GObject **sim, gpointer end)
{
    g_assert_cmpstr (name, ==, "sim");
    g_assert_null (end);
    *sim = self->sim ? g_object_ref (self->sim) : NULL;
}
#define g_object_get fixture_get_sim
"""
tests = r"""
static void
test_slow_present_sim (void)
{
    MMIfaceModem modem = { .sim = g_object_new (G_TYPE_OBJECT, NULL) };
    guint budget_seconds;

    budget_seconds = load_unlock_required_max_retries (&modem) * UNLOAD_REQUIRED_RETRY_TIMEOUT_SECS;
    /* Observed: first unlock check around uptime 65 s, primary USIM ready
     * around 134 s. Allow its 70 s startup plus a small timing margin. */
    g_assert_cmpuint (budget_seconds, >=, 75);
    g_assert_cmpuint (budget_seconds, <=, 120);
    g_object_unref (modem.sim);
}

static void
test_empty_slot_stays_short (void)
{
    MMIfaceModem modem = { 0 };
    guint budget_seconds;

    budget_seconds = load_unlock_required_max_retries (&modem) * UNLOAD_REQUIRED_RETRY_TIMEOUT_SECS;
    g_assert_cmpuint (budget_seconds, ==, 14);
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    g_test_add_func ("/uim/startup/slow-present-sim", test_slow_present_sim);
    g_test_add_func ("/uim/startup/empty-slot", test_empty_slot_stays_short);
    return g_test_run ();
}
"""
flags = shlex.split(
    subprocess.check_output(
        ["pkg-config", "--cflags", "--libs", "gobject-2.0"], text=True
    )
)
with tempfile.TemporaryDirectory(
    prefix="mm-uim-budget-", dir=os.getenv("TMPDIR", "/dev/shm")
) as directory:
    program, binary = Path(directory) / "test.c", Path(directory) / "test"
    program.write_text(prefix + constants + "\n" + function + tests)
    subprocess.run(
        [
            os.getenv("CC", "cc"),
            "-std=c11",
            "-Wall",
            "-Werror",
            str(program),
            "-o",
            str(binary),
            *flags,
        ],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
