#!/usr/bin/env python3
"""Replay source changes using the patched MM decision and libqmi wire fields."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "src/mm-broadband-modem-qmi.c").read_text()
start = source.index("static guint\nlocal_ringback_index (")
end = source.index("static void\nupdate_local_ringback (", start)
test = r"""
#include <libqmi-glib.h>
#include <ModemManager.h>

typedef struct {
    guint index;
    MMCallDirection direction;
    MMCallState state;
    gboolean local;
} MMCallInfo, MMBaseCall;

#define MM_GDBUS_CALL(c) (c)
#define mm_base_call_get_index(c) ((c)->index)
#define mm_base_call_get_direction(c) ((c)->direction)
#define mm_base_call_get_state(c) ((c)->state)
#define mm_gdbus_call_set_local_ringback(c, v) ((c)->local = (v))
""" + source[start:end] + r"""
int main (void)
{
    MMCallInfo info = { 7, MM_CALL_DIRECTION_OUTGOING, MM_CALL_STATE_RINGING_OUT };
    MMBaseCall call = info;
    GList calls = { &info };
    QmiIndicationVoiceAllCallStatusOutputAlertingTypeCall alert = { .id = 7 };
    GArray alerts = { (gchar *) &alert, 1 };

    g_assert_cmpuint (local_ringback_index (NULL, &alerts), ==, 0);
    g_assert_cmpuint (local_ringback_index (&calls, NULL), ==, 0);
    /* Network, five identical UE updates, network, unknown. */
    const guint8 sequence[] = { 0, 1, 1, 1, 1, 1, 0, 255 };
    for (guint i = 0; i < G_N_ELEMENTS (sequence); i++) {
        alert.alert_type = sequence[i];
        guint index = local_ringback_index (&calls, &alerts);
        set_local_ringback (&call, GUINT_TO_POINTER (index));
        g_assert_cmpint (call.local, ==, sequence[i] == 1);
    }
    alert.alert_type = 1;
    alert.id++;
    g_assert_cmpuint (local_ringback_index (&calls, &alerts), ==, 0);
    alert.id--;
    alerts.len = 2;
    g_assert_cmpuint (local_ringback_index (&calls, &alerts), ==, 0);
    alerts.len = 1;
    calls.next = &calls;
    g_assert_cmpuint (local_ringback_index (&calls, &alerts), ==, 0);
    calls.next = NULL;
    info.direction = MM_CALL_DIRECTION_INCOMING;
    g_assert_cmpuint (local_ringback_index (&calls, &alerts), ==, 0);
    info.direction = MM_CALL_DIRECTION_OUTGOING;
    info.state = MM_CALL_STATE_ACTIVE;
    g_assert_cmpuint (local_ringback_index (&calls, &alerts), ==, 0);
    set_local_ringback (&call, GUINT_TO_POINTER (8));
    g_assert_false (call.local);
    call.state = MM_CALL_STATE_ACTIVE;
    set_local_ringback (&call, GUINT_TO_POINTER (7));
    g_assert_false (call.local);
    call.state = MM_CALL_STATE_RINGING_OUT;
    call.direction = MM_CALL_DIRECTION_INCOMING;
    set_local_ringback (&call, GUINT_TO_POINTER (7));
    g_assert_false (call.local);
    return 0;
}
"""
with tempfile.TemporaryDirectory(dir=".") as directory:
    exe = Path(directory).resolve() / "voice-test"
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "qmi-glib"], text=True).split()
    headers = next(Path(os.environ["out"]).glob("include/*/ModemManager.h")).parent
    subprocess.run(["gcc", "-I", str(headers), "-Wall", "-Werror", "-x", "c", "-", "-o", str(exe), *flags],
                   input=test, text=True, check=True)
    subprocess.run([exe], check=True, timeout=5)
