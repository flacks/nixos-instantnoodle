#!/usr/bin/env python3
"""Exercise actual NM deactivation against unrelated connected bearers.

The C seam replaces GObject/refcounting and the MM transport, not NM's cleanup
or disconnect implementation. Full package compilation remains a separate gate.
"""

import os
from pathlib import Path
import resource
import shlex
import subprocess
import sys
import tempfile


source = (Path(sys.argv[1]) / "src/core/devices/wwan/nm-modem-broadband.c").read_text()


def function(name):
    start = source.index("\n" + name + "(") + 1
    end = source.index("\n}\n", start) + 3
    return source[start:end]


context_end = source.index("} DisconnectContext;") + len("} DisconnectContext;")
context_start = source.rfind("typedef struct {", 0, context_end)
prepare = function("modem_act_stage1_prepare")
prepare = prepare[: prepare.index("    /* Allocate new context")] + "    return 1;\n}\n"

prefix = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int gboolean;
typedef void *gpointer;
typedef int NMActStageReturn;
typedef int NMDeviceStateReason;
typedef void NMDevice;
typedef void NMConnection;
typedef struct { bool cancelled; } GCancellable;
typedef struct { const char *path; bool connected; } MMBearer;
typedef struct { MMBearer *bearers[3]; } MMModemSimple;
typedef struct NMModemBroadband NMModemBroadband;
typedef NMModemBroadband NMModem;
typedef void (*_NMModemDisconnectCallback)(NMModem *, void *, void *);
struct NMModemBroadband {
    struct {
        MMBearer *bearer;
        void *ipv4_config, *ipv6_config, *ctx, *modem_object;
        MMModemSimple *simple_iface;
        char *disconnect_bearer_path;
        unsigned int pin_tries;
    } _priv;
};
static unsigned int requests, cleanups, idle_completions;
static char requested_path[128];
static MMModemSimple iface;
static void parent_cleanup(NMModem *m, NMDevice *d, gboolean p) { cleanups++; }
static struct { void (*deactivate_cleanup)(NMModem *, NMDevice *, gboolean); }
    parent_class = { parent_cleanup };
#define nm_modem_broadband_parent_class (&parent_class)
#define NM_MODEM_BROADBAND(x) ((NMModemBroadband *) (x))
#define NM_MODEM(x) ((NMModem *) (x))
#define NM_MODEM_CLASS(x) (x)
#define NM_SET_OUT(p, v) do { if (p) *(p) = (v); } while (0)
#define NM_ACT_STAGE_RETURN_FAILURE (-1)
#define NM_DEVICE_STATE_REASON_MODEM_INIT_FAILED 1
#define _LOGD(...) ((void) 0)
#define _LOGW(...) ((void) 0)
#define g_slice_new0(t) ((t *) calloc(1, sizeof(t)))
#define g_clear_object(p) (*(p) = NULL)
#define g_signal_handlers_disconnect_by_data(object, data) ((void) 0)
#define nm_clear_g_free(p) do { free(*(p)); *(p) = NULL; } while (0)
#define g_strdup(s) strdup(s)
static void *g_object_ref(void *p) { return p; }
static void *nm_g_object_ref(void *p) { return p; }
static bool g_cancellable_is_cancelled(GCancellable *c) { return c && c->cancelled; }
static void connect_context_clear(NMModemBroadband *m) { m->_priv.ctx = NULL; }
static void _nm_modem_set_apn(NMModem *m, const char *apn) { assert(!apn); }
static MMModemSimple *mm_object_get_modem_simple(void *p) { return &iface; }
static const char *mm_bearer_get_path(MMBearer *b) { return b->path; }
static void simple_disconnect_ready(void) {}
static void disconnect_context_complete_on_idle(void) {}
static void nm_utils_invoke_on_idle(GCancellable *c, void (*cb)(void), void *data)
{
    idle_completions++;
    free(data);
}
static void mm_modem_simple_disconnect(MMModemSimple *m, const char *path,
                                       GCancellable *c, void (*cb)(void), void *data)
{
    requests++;
    snprintf(requested_path, sizeof(requested_path), "%s", path ? path : "/");
    for (size_t i = 0; i < 3; i++)
        if (m->bearers[i] && (!path || !strcmp(path, m->bearers[i]->path)))
            m->bearers[i]->connected = false;
    free(data);
}
"""

tests = r"""
int main(int argc, char **argv)
{
    assert(argc == 2);
    MMBearer data = { "/bearer/data", true };
    MMBearer foreign = { "/bearer/foreign-ims", true };
    MMBearer replacement = { "/bearer/replacement", true };
    iface = (MMModemSimple) { { &data, &foreign, &replacement } };
    NMModemBroadband modem = { ._priv = { .bearer = &data, .simple_iface = &iface } };
    GCancellable cancellation = { .cancelled = true };

    if (!strcmp(argv[1], "unowned-legacy-abort"))
        modem._priv.bearer = NULL;
    deactivate_cleanup(&modem, NULL, false);
    assert(!modem._priv.bearer && cleanups == 1);

    if (!strcmp(argv[1], "cancelled-then-retry")) {
        disconnect(&modem, true, &cancellation, NULL, NULL);
        assert(requests == 0 && idle_completions == 1);
        assert(data.connected && foreign.connected);
    }
    if (!strcmp(argv[1], "missing-interface-then-retry")) {
        modem._priv.simple_iface = NULL;
        disconnect(&modem, true, NULL, NULL, NULL);
        assert(requests == 0 && idle_completions == 1);
        assert(data.connected && foreign.connected);
        modem._priv.simple_iface = &iface;
    }
    if (!strcmp(argv[1], "new-pending-connect-abort")) {
        assert(modem_act_stage1_prepare(&modem, NULL, NULL) == 1);
        assert(!modem._priv.disconnect_bearer_path);
    }

    disconnect(&modem, true, NULL, NULL, NULL);
    assert(requests == 1 && !data.connected);
    if (!strcmp(argv[1], "unowned-legacy-abort") ||
        !strcmp(argv[1], "new-pending-connect-abort")) {
        assert(!strcmp(requested_path, "/") && !foreign.connected);
    } else {
        /* A normal deactivation owns data, never the unrelated IMS bearer. */
        assert(!strcmp(requested_path, data.path));
        assert(foreign.connected && replacement.connected);
        if (!strcmp(argv[1], "duplicate-cleanup-disconnect")) {
            deactivate_cleanup(&modem, NULL, false);
            disconnect(&modem, true, NULL, NULL, NULL);
            assert(requests == 2 && !strcmp(requested_path, data.path));
            assert(foreign.connected);
        }
        if (!strcmp(argv[1], "new-owned-bearer")) {
            assert(modem_act_stage1_prepare(&modem, NULL, NULL) == 1);
            modem._priv.bearer = &replacement;
            deactivate_cleanup(&modem, NULL, false);
            disconnect(&modem, true, NULL, NULL, NULL);
            assert(requests == 2 && !strcmp(requested_path, replacement.path));
            assert(!replacement.connected && foreign.connected);
        }
    }
    free(modem._priv.disconnect_bearer_path);
    puts(argv[1]);
    return 0;
}
"""

cases = (
    "owned-data-only",
    "duplicate-cleanup-disconnect",
    "new-owned-bearer",
    "cancelled-then-retry",
    "missing-interface-then-retry",
    "unowned-legacy-abort",
    "new-pending-connect-abort",
)
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
with tempfile.TemporaryDirectory(prefix="nm-owned-bearer-") as directory:
    program, binary = Path(directory) / "test.c", Path(directory) / "test"
    program.write_text(
        prefix
        + source[context_start:context_end]
        + ("\nstatic void\n" + function("clear_bearer") if "\nclear_bearer(" in source else "")
        + "\nstatic void\n"
        + function("disconnect")
        + "\nstatic void\n"
        + function("deactivate_cleanup")
        + "\nstatic NMActStageReturn\n"
        + prepare
        + tests
    )
    subprocess.run(
        shlex.split(os.getenv("CC", "cc"))
        + [
            "-std=gnu11",
            "-Wall",
            "-Werror",
            "-Wno-unused-function",
            str(program),
            "-o",
            str(binary),
        ],
        check=True,
    )
    failures = []
    for case in cases:
        result = subprocess.run([str(binary), case], capture_output=True, text=True)
        print(f"{case}: {'PASS' if result.returncode == 0 else 'FAIL'}")
        if result.returncode:
            failures.append(case)
    if failures:
        raise SystemExit("Foreign-bearer ownership regression: " + ", ".join(failures))
print(f"NetworkManager bearer ownership: {len(cases)} cases passed")
