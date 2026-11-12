#!/usr/bin/env python3
"""Exercise the real NM bearer callbacks with GObject notifications/refcounts.

Only MM's transport and the surrounding device are adapters. The source's
connect, cleanup, disposal, loss signal and device callback execute unchanged.
Missing loss plumbing on the baseline is intentionally a runtime RED.
"""
import os
from pathlib import Path
import resource
import shlex
import subprocess
import sys
import tempfile

root = Path(sys.argv[1])
wwan = root / "src/core/devices/wwan"
source = (wwan / "nm-modem-broadband.c").read_text()
modem = (wwan / "nm-modem.c").read_text()
device = (wwan / "nm-device-modem.c").read_text()
public = (root / "src/libnm-core-public/nm-dbus-interface.h").read_text()


def function(text, name, optional=False):
    marker = "\n" + name + "("
    if marker not in text and optional:
        return ""
    start = text.index(marker) + 1
    return text[start:text.index("\n}\n", start) + 3]


def enum(name):
    end = public.index("} " + name + ";") + len(name) + 3
    return public[public.rfind("typedef enum {", 0, end):end]


signal_enum_end = modem.index("\n};", modem.index("    PPP_STATS,")) + 3
signal_enum = modem[modem.rfind("enum {", 0, signal_enum_end):signal_enum_end]
registration = binding = emitter = callback = ""
if "    DATA_DISCONNECTED," in signal_enum:
    begin = modem.index("    signals[DATA_DISCONNECTED] = g_signal_new(")
    registration = modem[begin:modem.index(");", begin) + 2]
    emitter = "void\n" + function(modem, "nm_modem_emit_data_disconnected")
    callback = "static void\n" + function(device, "data_disconnected_cb")
    binding = next(line for line in function(device, "set_modem").splitlines()
                   if "g_signal_connect(modem, NM_MODEM_DATA_DISCONNECTED," in line)

prefix = r"""
#include <assert.h>
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

typedef struct { GObject parent; gboolean connected; const char *path; } FakeBearer;
typedef struct { GObjectClass parent; } FakeBearerClass;
G_DEFINE_TYPE(FakeBearer, fake_bearer, G_TYPE_OBJECT)
static void bearer_get(GObject *o, guint id, GValue *v, GParamSpec *p)
{ assert(id == 1); g_value_set_boolean(v, ((FakeBearer *)o)->connected); }
static void fake_bearer_class_init(FakeBearerClass *c)
{
    GObjectClass *o = G_OBJECT_CLASS(c);
    o->get_property = bearer_get;
    g_object_class_install_property(o, 1, g_param_spec_boolean("connected", "", "",
        TRUE, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));
}
static void fake_bearer_init(FakeBearer *b) { b->connected = TRUE; }
typedef FakeBearer MMBearer;
typedef GObject MMModemSimple;
typedef GObject MMBearerIpConfig;
typedef int NMModemIPMethod;
typedef struct {
    GError *first_error;
    unsigned ip_type_tries, ip_types_i, step;
} ConnectContext;
typedef struct {
    GObject parent;
    struct {
        MMBearer *bearer;
        MMBearerIpConfig *ipv4_config, *ipv6_config;
        GObject *modem_iface, *modem_3gpp_iface, *simple_iface, *sim_iface, *modem_object;
        ConnectContext *ctx;
        char *disconnect_bearer_path;
        unsigned pin_tries;
    } _priv;
    unsigned prepared, failed, port_calls, aggregate_state;
} Fixture;
typedef struct { GObjectClass parent; } FixtureClass;
typedef Fixture NMModemBroadband;
typedef Fixture NMModem;
typedef struct {
    int state;
    unsigned failures;
    int reason;
    gboolean synchronous_cleanup;
    NMModem *modem;
} NMDevice;
typedef struct { GObjectClass parent; void (*deactivate_cleanup)(NMModem *, NMDevice *, gboolean); } Parent;
static Parent parent_stub;
#define nm_modem_broadband_parent_class (&parent_stub)
#define NM_MODEM_CLASS(x) ((Parent *)(x))
#define NM_MODEM_BROADBAND(x) ((NMModemBroadband *)(x))
#define NM_MODEM(x) ((NMModem *)(x))
#define NM_DEVICE(x) ((NMDevice *)(x))
#define NM_MODEM_BROADBAND_GET_PRIVATE(x) (&(x)->_priv)
#define NM_MODEM_DATA_DISCONNECTED "data-disconnected"
#define NM_MODEM_IP_METHOD_UNKNOWN 0
#define NM_PLATFORM_GET NULL
#define NM_IS_MODEM(x) G_IS_OBJECT(x)
#define MM_MOBILE_EQUIPMENT_ERROR (g_quark_from_static_string("mm-equipment"))
#define MM_MOBILE_EQUIPMENT_ERROR_SIM_PIN 1
#define MM_CORE_ERROR (g_quark_from_static_string("mm-core"))
#define MM_CORE_ERROR_UNAUTHORIZED 2
#define MM_CORE_ERROR_RETRY 3
#define MM_MODEM_LOCK_SIM_PIN 1
#define _LOGW(...) ((void)0)
#define _LOGD(...) ((void)0)
#define nm_assert(x) g_assert(x)
#define nm_clear_g_free(p) g_clear_pointer((p), g_free)
#define gs_unref_object __attribute__((cleanup(g_object_unref_cleanup)))
static void g_object_unref_cleanup(void *p) { g_clear_object((GObject **)p); }
static MMBearer *returned_bearer;
static void connect_context_clear(NMModemBroadband *s)
{ if (s->_priv.ctx) g_clear_error(&s->_priv.ctx->first_error); s->_priv.ctx = NULL; }
static void connect_context_step(NMModemBroadband *s) { s->prepared++; }
static void ask_for_pin(NMModemBroadband *s) { assert(FALSE); }
static int mm_modem_get_unlock_required(GObject *m) { return 0; }
static MMBearer *mm_modem_simple_connect_finish(MMModemSimple *m, GAsyncResult *r, GError **e)
{ return g_object_ref(returned_bearer); }
static MMBearerIpConfig *mm_bearer_get_ipv4_config(MMBearer *b) { return NULL; }
static MMBearerIpConfig *mm_bearer_get_ipv6_config(MMBearer *b) { return NULL; }
static NMModemIPMethod get_bearer_ip_method(MMBearerIpConfig *c) { return 0; }
static gboolean mm_bearer_get_connected(MMBearer *b) { return b->connected; }
static const char *mm_bearer_get_interface(MMBearer *b) { return "test-data"; }
static const char *mm_bearer_get_path(MMBearer *b) { return b->path; }
static unsigned mm_bearer_get_ip_timeout(MMBearer *b) { return 20; }
static gboolean nm_modem_set_data_port(NMModem *s, void *platform, const char *name,
    NMModemIPMethod ip4, NMModemIPMethod ip6, unsigned timeout, GError **error)
{ s->port_calls++; return TRUE; }
static void nm_modem_emit_prepare_result(NMModem *s, gboolean success, int reason)
{ assert(!success); s->failed++; }
static void parent_cleanup(NMModem *m, NMDevice *d, gboolean p) { }
static void deactivate_cleanup(NMModem *, NMDevice *, gboolean);
static int nm_device_get_state(NMDevice *d) { return d->state; }
static void nm_device_state_changed(NMDevice *d, int state, int reason)
{
    d->state = state; d->reason = reason; d->failures++;
    if (d->synchronous_cleanup) deactivate_cleanup(d->modem, d, FALSE);
}
"""

fixture_type = r"""
static void dispose(GObject *);
G_DEFINE_TYPE(Fixture, fixture, G_TYPE_OBJECT)
static void fixture_class_init(FixtureClass *c)
{
    GObjectClass *object_class = G_OBJECT_CLASS(c);
    parent_stub.parent.g_type_class.g_type = G_TYPE_OBJECT;
    parent_stub.parent.dispose = G_OBJECT_CLASS(fixture_parent_class)->dispose;
    parent_stub.deactivate_cleanup = parent_cleanup;
    object_class->dispose = dispose;
    REGISTRATION
}
static void fixture_init(Fixture *s) { s->aggregate_state = 12; }
static void bind_device(NMModem *modem, NMDevice *self) { BINDING }
""".replace("REGISTRATION", registration).replace("BINDING", binding)

tests = r"""
static void notify(MMBearer *b, gboolean connected)
{ b->connected = connected; g_object_notify(G_OBJECT(b), "connected"); }
static gboolean watching(MMBearer *b, Fixture *s)
{ return g_signal_handler_find(b, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, s) != 0; }
int main(int argc, char **argv)
{
    assert(argc == 2);
    Fixture *s = g_object_new(fixture_get_type(), NULL);
    MMBearer *data = g_object_new(fake_bearer_get_type(), NULL);
    MMBearer *ims = g_object_new(fake_bearer_get_type(), NULL);
    MMBearer *replacement = g_object_new(fake_bearer_get_type(), NULL);
    data->path = "/test/data"; ims->path = "/test/ims"; replacement->path = "/test/new";
    NMDevice d = { .state = NM_DEVICE_STATE_ACTIVATED, .modem = s };
    ConnectContext ctx = {0};
    s->_priv.ctx = &ctx; returned_bearer = data;
    bind_device(s, &d);
    if (!strcmp(argv[1], "already-disconnected")) data->connected = FALSE;
    connect_ready(NULL, NULL, s);

    if (!strcmp(argv[1], "already-disconnected")) {
        assert(s->failed == 1 && s->prepared == 0 && s->port_calls == 0);
        goto out;
    }
    assert(s->prepared == 1 && !s->failed && s->port_calls == 1);
    if (!strcmp(argv[1], "unrelated-bearer")) {
        notify(ims, FALSE); assert(d.failures == 0 && data->connected); goto out;
    }
    if (!strcmp(argv[1], "cleanup-detaches")) {
        deactivate_cleanup(s, &d, FALSE);
        assert(!s->_priv.bearer && !strcmp(s->_priv.disconnect_bearer_path, data->path));
        assert(!watching(data, s));
        notify(data, FALSE); assert(d.failures == 0 && ims->connected); goto out;
    }
    if (!strcmp(argv[1], "dispose-detaches")) {
        g_object_run_dispose(G_OBJECT(s));
        assert(!s->_priv.bearer && !watching(data, s));
        notify(data, FALSE); assert(d.failures == 0 && ims->connected); goto out;
    }
    if (!strcmp(argv[1], "new-bearer-ignores-old")) {
        deactivate_cleanup(s, &d, FALSE);
        s->_priv.ctx = &ctx; returned_bearer = replacement;
        connect_ready(NULL, NULL, s);
        notify(data, FALSE); assert(d.failures == 0);
#if HAVE_BEARER_OBSERVER
        /* A stale already-dispatched callback cannot fail the replacement. */
        bearer_connected_changed(data, NULL, s); assert(d.failures == 0);
#endif
        notify(replacement, FALSE); assert(d.failures == 1 && ims->connected); goto out;
    }
    if (!strcmp(argv[1], "deactivating-stays-intentional")) d.state = NM_DEVICE_STATE_DEACTIVATING;
    if (!strcmp(argv[1], "disconnected-stays-intentional")) d.state = NM_DEVICE_STATE_DISCONNECTED;
    if (!strcmp(argv[1], "activating-loss")) d.state = NM_DEVICE_STATE_CONFIG;
    if (!strcmp(argv[1], "reentrant-cleanup")) d.synchronous_cleanup = TRUE;
    const int previous_state = d.state;
    const gboolean intentional = previous_state == NM_DEVICE_STATE_DEACTIVATING ||
                                 previous_state == NM_DEVICE_STATE_DISCONNECTED;
    notify(data, FALSE);
    if (intentional) {
        assert(d.failures == 0 && d.state == previous_state); goto out;
    }
    assert(d.failures == 1 && d.state == NM_DEVICE_STATE_FAILED);
    assert(d.reason == NM_DEVICE_STATE_REASON_MODEM_NO_CARRIER);
    assert(s->aggregate_state == 12 && ims->connected);
    assert(!watching(data, s));
    notify(data, FALSE); assert(d.failures == 1);
out:
    g_object_unref(s); g_object_unref(data); g_object_unref(ims); g_object_unref(replacement);
    puts(argv[1]); return 0;
}
"""

parts = [prefix, enum("NMDeviceState"), enum("NMDeviceStateReason"), signal_enum,
         "static guint signals[LAST_SIGNAL];\n", emitter, callback]
for name in ("clear_bearer", "bearer_connected_changed"):
    body = function(source, name, optional=True)
    if body:
        parts.append("static void\n" + body)
parts.append("#define HAVE_BEARER_OBSERVER " + str(int("\nbearer_connected_changed(" in source)))
parts += ["static void\n" + function(source, "connect_ready"),
          "static void\n" + function(source, "deactivate_cleanup"),
          "typedef __typeof__(((Fixture *)0)->_priv) NMModemBroadbandPrivate;\n",
          "static void\n" + function(source, "dispose"), fixture_type, tests]

cases = ("owned-loss-with-ims", "already-disconnected", "activating-loss",
         "unrelated-bearer", "cleanup-detaches", "dispose-detaches",
         "new-bearer-ignores-old", "deactivating-stays-intentional",
         "disconnected-stays-intentional", "reentrant-cleanup")
flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
with tempfile.TemporaryDirectory(prefix="nm-bearer-liveness-") as directory:
    program, binary = Path(directory)/"test.c", Path(directory)/"test"
    program.write_text("\n".join(parts))
    subprocess.run(shlex.split(os.getenv("CC", "cc")) + ["-std=gnu11", "-Wall", "-Werror",
        "-Wno-unused-function", "-Wno-unused-variable", *shlex.split(os.getenv("LIVENESS_CFLAGS", "")),
        str(program), "-o", str(binary), *flags], check=True)
    failures = []
    for case in cases:
        result = subprocess.run([str(binary), case], capture_output=True, text=True,
                                env=dict(os.environ, G_DEBUG="fatal-warnings"))
        print(f"{case}: {'PASS' if result.returncode == 0 else 'FAIL'}")
        if result.returncode:
            failures.append(case)
            print(result.stderr[-1500:], file=sys.stderr)
    if failures:
        raise SystemExit("Bearer liveness regression: " + ", ".join(failures))
print(f"NetworkManager bearer liveness: {len(cases)} cases passed")
