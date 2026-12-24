"""Compile the real Phosh activation code with a deterministic toplevel list."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

root = Path(sys.argv[1]) / "src"
shell = (root / "shell.c").read_text()
manager = (root / "notifications/notify-manager.c").read_text()


def function(text, name):
    start = text.index("\n" + name + " (") + 1
    start = text.rindex("\n", 0, start - 1) + 1
    return text[start:text.index("\n}", start) + 3]


assert 'g_object_set_data (G_OBJECT (notification), "phosh-waydroid", NULL)' in manager
assert manager.count('"phosh-waydroid", GINT_TO_POINTER (android)') == 2
assert 'android = is_waydroid_target (desktop_id, actions)' in manager
assert 'if (locked)\n    priv->waydroid_deadline = 0;' in function(shell, "set_locked")
assert 'PHOSH_LOCKSCREEN_PAGE_UNLOCK' in function(manager, "on_notification_actioned")

code = r"""
#include <assert.h>
#include <stdbool.h>
#include <string.h>
typedef bool gboolean;
typedef unsigned int guint;
typedef const char PhoshToplevel;
typedef struct { guint n; const char *apps[3]; } PhoshToplevelManager;
typedef struct {
  bool locked, home;
  long long waydroid_deadline;
  PhoshToplevelManager *toplevel_manager;
} PhoshShellPrivate;
typedef PhoshShellPrivate PhoshShell;
typedef int PhoshNotifyManager;
typedef struct { void *target; } PhoshNotification;
static PhoshToplevelManager windows;
static PhoshShell shell = {false, true, 0, &windows};
static int forwarded, activated, folded;
static long long now = 123456;
#define TRUE true
#define FALSE false
#define G_USEC_PER_SEC 1000000
#define g_get_monotonic_time() now
#define g_strcmp0(a, b) strcmp(a, b)
#define g_str_has_prefix(s, p) (strncmp(s, p, strlen(p)) == 0)
#define g_return_if_fail assert
#define PHOSH_IS_SHELL(x) ((x) != NULL)
#define PHOSH_IS_TOPLEVEL_MANAGER(x) ((x) != NULL)
#define PHOSH_NOTIFICATION_DEFAULT_ACTION "default"
#define phosh_shell_get_default() (&shell)
#define phosh_shell_get_instance_private(s) (s)
#define phosh_toplevel_manager_get_num_toplevels(m) ((m)->n)
#define phosh_toplevel_manager_get_toplevel(m, i) ((m)->apps[i])
#define phosh_toplevel_get_app_id(t) (t)
#define phosh_toplevel_activate(t, seat) do { assert(!strcmp(t,"Waydroid")); activated++; } while(0)
#define phosh_home_set_state(home, state) (++folded)
#define phosh_notification_get_id(n) 17
#define phosh_notification_do_action(n, id, action) (++forwarded)
#define phosh_notification_get_resident(n) true
#define phosh_notification_close(...) ((void)0)
#define g_debug(...) ((void)0)
#define g_signal_emit(...) ((void)0)
#define G_OBJECT(n) (n)
#define g_object_get_data(n, key) ((n)->target)
"""
code += function(manager, "is_waydroid_target")
for name in ("present_waydroid_window", "phosh_shell_present_waydroid", "on_toplevel_added"):
    code += function(shell, name)
code += function(manager, "invoke_action")
code += r"""
int main(void) {
    const char *actions[] = {"reply", "default", "default", "", NULL};
    const char *label[] = {"reply", "default", NULL};
    const char *odd[] = {"default", NULL};
    assert(is_waydroid_target("waydroid.org.example", actions));
    assert(!is_waydroid_target("waydroid.", actions));
    assert(!is_waydroid_target("native.app", actions));
    assert(!is_waydroid_target(NULL, actions));
    assert(!is_waydroid_target("waydroid.org.example", label));
    assert(!is_waydroid_target("waydroid.org.example", odd));
    assert(!is_waydroid_target("waydroid.org.example", NULL));

    PhoshNotification guest = {&shell}, native = {NULL};
    windows = (PhoshToplevelManager){2, {"other", "Waydroid"}};
    invoke_action(NULL, &native, "default");
    invoke_action(NULL, &guest, "reply");
    assert(forwarded == 2 && !activated && !folded && !shell.waydroid_deadline);
    shell.locked = true;
    phosh_shell_present_waydroid(&shell);
    assert(!activated && !folded && !shell.waydroid_deadline);
    shell.locked = false;
    invoke_action(NULL, &guest, "default");
    assert(forwarded == 3 && activated == 1 && folded == 1);
    windows.apps[1] = "another";
    invoke_action(NULL, &guest, "default");
    assert(shell.waydroid_deadline > now && activated == 1 && folded == 1);
    on_toplevel_added(&shell, "other", &windows);
    assert(shell.waydroid_deadline > now && activated == 1 && folded == 1);
    now += 250000;
    on_toplevel_added(&shell, "Waydroid", &windows);
    assert(activated == 2 && folded == 2 && !shell.waydroid_deadline);
    on_toplevel_added(&shell, "Waydroid", &windows);
    assert(activated == 2 && folded == 2);
    invoke_action(NULL, &guest, "default");
    now = shell.waydroid_deadline + 1;
    on_toplevel_added(&shell, "Waydroid", &windows);
    assert(activated == 2 && folded == 2);
    windows.n = 1;
    on_toplevel_added(&shell, "other", &windows);
    assert(activated == 2 && folded == 3);
}
"""
with tempfile.TemporaryDirectory() as directory:
    test = Path(directory) / "activate"
    subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-x", "c", "-", "-o", test],
                   check=True, text=True, input=code)
    subprocess.run([test], check=True, timeout=5)
print("PASS Phosh Waydroid notification activation, inline actions, locks and late windows")
