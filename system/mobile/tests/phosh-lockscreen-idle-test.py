#!/usr/bin/env python3
"""Exercise Phosh's real lock-screen idle callbacks with a fake compositor.

The fake idle notifications advance only on explicit test events. This checks
timer ownership and brightness restoration, not physical backlight behavior.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile


def function(source, name):
    start = source.index('\n' + name + ' (') + 1
    opening = source.index('{', start)
    depth, end = 1, opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


MOCKS = r'''
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
typedef bool gboolean;
typedef unsigned guint;
typedef void GSettings;
typedef void PhoshWayland;
typedef void PhoshShell;
typedef void PhoshBrightnessManager;
typedef void PhoshCallsManager;
#define G_LIST_MODEL(x) (x)
#define PHOSH_STATE_LOCKED (1 << 2)
#define PHOSH_STATE_BLANKED (1 << 1)
#define PHOSH_STATE_SETTINGS (1 << 3)
#define PHOSH_STATE_OVERVIEW (1 << 4)
#define TRUE true
#define FALSE false
#define G_CALLBACK(x) (x)
#define g_return_if_fail(x) do { if (!(x)) abort(); } while (0)
#define PHOSH_IS_SCREEN_SAVER_MANAGER(x) ((x) != NULL)
#define PHOSH_STATE_FINGERPRINT_SCAN (1 << 5)
#define g_clear_pointer(p, fn) do { if (*(p)) { fn(*(p)); *(p)=NULL; } } while (0)
struct ext_idle_notification_v1 { unsigned interval; bool alive; };
struct ext_idle_notifier_v1 { int unused; };
struct ext_idle_notification_v1_listener {
  void (*idled)(void *, struct ext_idle_notification_v1 *);
  void (*resumed)(void *, struct ext_idle_notification_v1 *);
};
typedef struct {
  bool active;
  void *lockscreen_manager, *lockscreen_settings;
  void *brightness_manager, *primary_monitor;
  struct ext_idle_notification_v1 *lockscreen_dim, *lockscreen_blank;
} PhoshScreenSaverManager;
static bool locked, call, dimmed;
static unsigned timeout, dim_timeout=8, state, blanks, next;
static struct ext_idle_notification_v1 timers[128];
static PhoshShell *phosh_shell_get_default(void) { return (void *)1; }
static PhoshBrightnessManager *phosh_shell_get_brightness_manager(void *s) { return s; }
static void *phosh_shell_get_calls_manager(void *s) { return s; }
static const char *phosh_calls_manager_get_active_call_handle(void *s) { return call ? "call" : NULL; }
static unsigned g_list_model_get_n_items(void *s) { return call ? 1 : 0; }
static bool phosh_lockscreen_manager_get_locked(void *m) { return locked; }
static unsigned phosh_shell_get_state(void *s) { return state; }
static unsigned g_settings_get_uint(void *s, const char *key) {
  return strcmp(key,"dim-timeout")==0 ? dim_timeout : timeout;
}
static PhoshWayland *phosh_wayland_get_default(void) { return (void *)1; }
static struct ext_idle_notifier_v1 *phosh_wayland_get_ext_idle_notifier_v1(void *w) { return (void *)1; }
static void *phosh_wayland_get_wl_seat(void *w) { return w; }
static struct ext_idle_notification_v1 *ext_idle_notifier_v1_get_idle_notification(
  void *n, unsigned interval, void *s) {
  timers[++next]=(struct ext_idle_notification_v1){interval,true}; return &timers[next];
}
static void ext_idle_notification_v1_destroy(struct ext_idle_notification_v1 *t) { t->alive=false; }
static void ext_idle_notification_v1_add_listener(void *n, const void *l, void *s) {}
static void phosh_brightness_manager_set_lockscreen_dimmed(void *b, bool d) { dimmed=d; }
static void screen_saver_set_active(PhoshScreenSaverManager *m, bool a, bool l) { m->active=a; blanks++; }
static void check(bool value, const char *label) { if (!value) { fprintf(stderr,"FAIL: %s\n",label); exit(1); } }
'''

CASES = r'''
int main(void) {
  PhoshScreenSaverManager self={.brightness_manager=(void *)1,.primary_monitor=(void *)1};
  locked=true; timeout=10;
  lockscreen_idle_configure(&self);
  check(self.lockscreen_dim && self.lockscreen_dim->interval==8000, "dim at eight seconds");
  check(self.lockscreen_blank && self.lockscreen_blank->interval==10000, "blank at ten seconds");
  struct ext_idle_notification_v1 *old=self.lockscreen_dim;
  on_lockscreen_idle(&self,self.lockscreen_dim);
  check(dimmed && !self.active, "dim leaves display awake");
  on_lockscreen_activity(&self,self.lockscreen_dim);
  check(!dimmed && !self.active, "touch restores brightness without blanking");
  lockscreen_idle_configure(&self);
  check(!old->alive && self.lockscreen_dim!=old, "explicit wake replaces old deadline");
  on_lockscreen_idle(&self,old);
  check(!dimmed, "stale callback cannot dim");
  on_lockscreen_idle(&self,self.lockscreen_blank);
  check(self.active && blanks==1, "blank at deadline");
  lockscreen_idle_configure(&self);
  check(!self.lockscreen_dim && !self.lockscreen_blank && !dimmed, "blank retires watches and dim ownership");
  self.active=false; locked=false; lockscreen_idle_configure(&self);
  check(!self.lockscreen_blank, "unlocked session retains normal policy");
  locked=true; call=true; lockscreen_idle_configure(&self);
  check(!self.lockscreen_blank, "incoming and ongoing call not shortened");
  call=false; lockscreen_idle_configure(&self);
  check(self.lockscreen_blank, "hangup restores short deadline");
  old=self.lockscreen_blank; call=true;
  on_lockscreen_idle(&self,old);
  check(!self.active, "call wins a queued blank race");
  call=false; state=PHOSH_STATE_FINGERPRINT_SCAN;
  lockscreen_idle_configure(&self);
  check(!self.lockscreen_dim && !self.lockscreen_blank, "optical authentication owns brightness and awake interval");
  state=0; lockscreen_idle_configure(&self);
  check(self.lockscreen_blank, "authentication cleanup starts a fresh deadline");
  self.primary_monitor=NULL; lockscreen_idle_configure(&self);
  check(!self.lockscreen_blank, "removing the display retires timers");
  self.primary_monitor=(void *)1;
  timeout=30; dim_timeout=5; lockscreen_idle_configure(&self);
  check(self.lockscreen_dim && self.lockscreen_dim->interval==5000,
        "dim delay is independent of screen-off delay");
  check(self.lockscreen_blank && self.lockscreen_blank->interval==30000,
        "changing dim delay preserves screen-off delay");
  dim_timeout=0; lockscreen_idle_configure(&self);
  check(!self.lockscreen_dim && self.lockscreen_blank,
        "dimming can be disabled without disabling screen-off");
  dim_timeout=30; lockscreen_idle_configure(&self);
  check(!self.lockscreen_dim && self.lockscreen_blank,
        "equal delays skip dimming and retain screen-off");
  dim_timeout=31; lockscreen_idle_configure(&self);
  check(!self.lockscreen_dim && self.lockscreen_blank,
        "late dimming cannot run after screen-off");
  dim_timeout=5;
  call=false; timeout=0; lockscreen_idle_configure(&self);
  check(!self.lockscreen_blank, "zero uses normal screen-off policy");
  check(self.lockscreen_dim && self.lockscreen_dim->interval==5000,
        "dimming also works with the normal screen-off policy");
  dim_timeout=0; lockscreen_idle_configure(&self);
  check(!self.lockscreen_dim && !self.lockscreen_blank,
        "both zero retain the complete normal session policy");
  puts("lock-screen idle callback checks passed");
}
'''

BRIGHTNESS_MOCKS = r'''
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
typedef bool gboolean;
typedef void PhoshDBusBrightness;
typedef void GDBusMethodInvocation;
#define TRUE true
#define G_DBUS_ERROR 0
#define G_DBUS_ERROR_FILE_NOT_FOUND 1
#define PHOSH_BRIGHTNESS_MANAGER(x) ((PhoshBrightnessManager *)(x))
#define g_clear_handle_id(p, fn) (*(p)=0)
typedef struct {
  bool dimmed, lockscreen_dimmed;
  double *backlight;
  void *settings_power;
  double saved_brightness;
  struct { bool enabled; } auto_brightness;
  struct { unsigned id; } transition;
} PhoshBrightnessManager;
static double phosh_backlight_get_relative(double *b) { return *b; }
static void phosh_backlight_set_relative(double *b, double v) { *b=v; }
static int g_settings_get_int(void *s, const char *k) { return 30; }
static void on_auto_brightness_changed(void *s) {}
static void phosh_dbus_brightness_complete_set_dimming(void *s, void *i) {}
static void g_dbus_method_invocation_return_error(void *i, int d, int c, const char *m) {}
static void check(bool value, const char *label) {
  if (!value) { fprintf(stderr,"FAIL: %s\n",label); exit(1); }
}
'''

BRIGHTNESS_CASES = r'''
int main(void) {
  double level=0.8;
  PhoshBrightnessManager self={.backlight=&level,.saved_brightness=-1,.transition.id=5};
  phosh_brightness_manager_set_lockscreen_dimmed(&self,true);
  check(level==0.3 && self.saved_brightness==0.8 && !self.transition.id,
        "lockscreen dim saves brightness and cancels automatic transition");
  phosh_brightness_manager_set_lockscreen_dimmed(&self,true);
  phosh_brightness_manager_handle_set_dimming((void *)&self,NULL,true);
  phosh_brightness_manager_set_lockscreen_dimmed(&self,false);
  check(level==0.3 && self.saved_brightness==0.8,"GSD retains dim ownership");
  phosh_brightness_manager_handle_set_dimming((void *)&self,NULL,false);
  check(level==0.8 && self.saved_brightness==-1,"last owner restores original brightness");
  phosh_brightness_manager_handle_set_dimming((void *)&self,NULL,false);
  check(level==0.8,"repeated release preserves brightness");
  level=0.1;
  phosh_brightness_manager_set_lockscreen_dimmed(&self,true);
  check(level==0.1,"dimming cannot increase an already low brightness");
  phosh_brightness_manager_set_lockscreen_dimmed(&self,false);
  check(level==0.1,"low brightness remains low after release");
  puts("brightness ownership checks passed");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--brightness-source', type=Path)
    args = parser.parse_args()
    source = args.source.read_text()
    code = MOCKS
    for name, result in [('lockscreen_idle_enabled', 'gboolean'),
                         ('lockscreen_idle_clear', 'void'),
                         ('on_lockscreen_idle', 'void'),
                         ('on_lockscreen_activity', 'void')]:
        code += '\nstatic ' + result + '\n' + function(source, name) + '\n'
    code += '\nstatic const struct ext_idle_notification_v1_listener lockscreen_idle_listener = { on_lockscreen_idle, on_lockscreen_activity };\n'
    code += '\nstatic void\n' + function(source, 'lockscreen_idle_configure') + '\n' + CASES
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        (root / 'callbacks.c').write_text(code)
        subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-Wno-unused-parameter', '-Wno-unused-function',
                        '-fsanitize=undefined', '-o', str(root / 'test'),
                        str(root / 'callbacks.c')], check=True)
        subprocess.run([str(root / 'test')], check=True)
        if args.brightness_source:
            brightness = args.brightness_source.read_text()
            code = BRIGHTNESS_MOCKS
            for name, result in [('set_dimming', 'void'),
                                 ('phosh_brightness_manager_set_lockscreen_dimmed', 'void'),
                                 ('phosh_brightness_manager_handle_set_dimming', 'gboolean')]:
                code += '\nstatic ' + result + '\n' + function(brightness, name) + '\n'
            (root / 'brightness.c').write_text(code + BRIGHTNESS_CASES)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-Wno-unused-parameter', '-Wno-unused-function',
                            '-fsanitize=undefined', '-o', str(root / 'brightness'),
                            str(root / 'brightness.c')], check=True)
            subprocess.run([str(root / 'brightness')], check=True)


if __name__ == '__main__':
    main()
