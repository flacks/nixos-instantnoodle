#!/usr/bin/env python3
"""Exercise GeoClue's actual post-agent authorization dispatch with fake peers."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "src/gclue-service-client.c").read_text()
start = source.index("static void\nhandle_post_agent_check_auth (")
end = source.index("\nstatic gboolean\nhandle_pending_auth", start)
function = source[start:end]
fixture = r'''
#include <assert.h>
#include <stddef.h>
typedef unsigned int guint32;
typedef int gboolean;
typedef int gint;
typedef unsigned int GClueAccuracyLevel;
typedef int GClueAppPerm;
typedef int GClueConfig;
enum { GCLUE_APP_PERM_ALLOWED, GCLUE_APP_PERM_DISALLOWED, GCLUE_APP_PERM_ASK_AGENT };
enum { G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED };
typedef struct { void *client_info; void *agent_proxy; } GClueServiceClientPrivate;
typedef struct { GClueServiceClientPrivate *priv; } Client;
typedef struct { Client *client; void *invocation; const char *desktop_id; unsigned accuracy_level; } StartData;
#define GCLUE_SERVICE_CLIENT(x) (x)
#define G_DBUS_PROXY(x) (x)
#define g_debug(...) ((void)0)
static int max_level, permission, native, started, asked, denied, freed;
static int proxy_timeout = -1;
static int g_dbus_proxy_get_default_timeout(void *p) { return proxy_timeout; }
static void g_dbus_proxy_set_default_timeout(void *p, int timeout) { proxy_timeout = timeout; }
static guint32 gclue_client_info_get_user_id(void *p) { return 1000; }
static int gclue_agent_get_max_accuracy_level(void *p) { return max_level; }
static void g_dbus_method_invocation_return_error(void *p, int a, int b, const char *s, ...) { denied++; }
static void start_data_free(StartData *d) { freed++; }
static int ensure_valid_accuracy_level(int requested, int max) { return requested < max ? requested : max; }
static GClueConfig *gclue_config_get_singleton(void) { return NULL; }
static int gclue_config_get_app_perm(void *p, const char *id, void *info) { return permission; }
static const char *gclue_client_info_get_xdg_id(void *p) { return native ? NULL : "example.App"; }
static void complete_start(StartData *d) { started++; }
static void on_authorize_app_ready(void) { }
static void gclue_agent_call_authorize_app(void *p, const char *id, int level, void *c, void (*cb)(void), StartData *d) {
    assert(cb == on_authorize_app_ready); assert(level <= max_level);
    assert(proxy_timeout == 300000); asked++;
}
'''
main = r'''
int main(void) {
    GClueServiceClientPrivate priv = {0}; Client client = { &priv };
    for (native = 0; native <= 1; native++) {
        for (int enabled = 0; enabled <= 1; enabled++) {
            for (int allowed = 0; allowed <= 1; allowed++) {
                StartData data = { &client, NULL, "example.App", 8 };
                max_level = enabled ? 6 : 0;
                permission = allowed ? GCLUE_APP_PERM_ALLOWED : GCLUE_APP_PERM_ASK_AGENT;
                started = asked = denied = freed = 0;
                handle_post_agent_check_auth(&data);
                assert(proxy_timeout == -1);
                assert(denied == !enabled && freed == !enabled);
                assert(started == (enabled && allowed));
                assert(asked == (enabled && !allowed));
                if (enabled) assert(data.accuracy_level == 6);
            }
        }
    }
    return 0;
}
'''
with tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR", "/dev/shm")) as directory:
    path = Path(directory)
    (path / "test.c").write_text(fixture + function + main)
    subprocess.run([os.environ.get("CC", "cc"), "-Werror=implicit-function-declaration",
                    str(path / "test.c"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)
print("PASS: 8 native/sandbox authorization cases, including global disable and accuracy limits")
