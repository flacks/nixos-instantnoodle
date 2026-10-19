#!/usr/bin/env python3
"""Exercise the actual patched GSD/Phosh resume callbacks with ordered events.

This checks callback decisions and their shared wake protocol. It does not
replace a full daemon build or a physical input/suspend test.
"""
import argparse
from pathlib import Path
import subprocess
import tarfile
import tempfile


def function(source, name):
    start = source.index("\n" + name + " (") + 1
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


MOCKS = r'''
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
typedef int gboolean;
typedef unsigned int guint;
typedef void *gpointer;
typedef int GSimpleAction;
typedef int GVariant;
typedef int PhoshDBusLoginManager;
typedef int PhoshIdleManager;
typedef int GnomeIdleMonitor;
typedef int GsdPowerIdleMode;
typedef int GsdPowerActionType;
typedef int gint;
typedef int GsmInhibitorFlag;
typedef void GSettings;
typedef char gchar;
enum { GSD_POWER_ACTION_NOTHING, GSD_POWER_ACTION_SUSPEND,
       GSD_POWER_ACTION_HIBERNATE, GSD_POWER_ACTION_SHUTDOWN,
       GSD_POWER_ACTION_BLANK, GSD_POWER_ACTION_INTERACTIVE, GSD_POWER_ACTION_LOGOUT };
enum { GSM_INHIBITOR_FLAG_LOGOUT=1, GSM_INHIBITOR_FLAG_SUSPEND=4, GSM_INHIBITOR_FLAG_IDLE=8 };
typedef struct { const char *message; } GError;
typedef gboolean (*GSourceFunc)(gpointer);
enum { NORMAL, DIM, BLANK, SLEEP };
#define TRUE 1
#define FALSE 0
#define GSD_POWER_IDLE_MODE_NORMAL NORMAL
#define GSD_POWER_IDLE_MODE_DIM DIM
#define GSD_POWER_IDLE_MODE_BLANK BLANK
#define GSD_POWER_IDLE_MODE_SLEEP SLEEP
#define GSD_POWER_MANAGER(p) ((GsdPowerManager *)(p))
#define POWER_UP_TIME_ON_AC 10
#define G_MAXINT INT_MAX
#define CLAMP(v, low, high) ((v) < (low) ? (low) : ((v) > (high) ? (high) : (v)))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define SCREENSAVER_TIMEOUT_BLANK 30
#define IDLE_DELAY_TO_IDLE_DIM_MULTIPLIER 0.8
#define MINIMUM_IDLE_DIM_DELAY 10
#define IDLE_DIM_BLANK_DISABLED_MIN 60
#define g_str_equal(a, b) (strcmp((a), (b)) == 0)
#define g_str_has_prefix(a, b) (strncmp((a), (b), strlen(b)) == 0)
#define LONG_PRESS_TIMEOUT 1
#define PHOSH_SCREEN_SAVER_MANAGER(p) ((PhoshScreenSaverManager *)(p))
#define PHOSH_IS_SCREEN_SAVER_MANAGER(p) ((p) != NULL)
#define g_return_if_fail(p) do { if (!(p)) abort(); } while (0)
#define g_debug(...) ((void)0)
#define g_warning(...) ((void)0)
#define g_source_set_name_by_id(...) ((void)0)
#define g_source_remove(...) ((void)0)
#define g_clear_handle_id(p, fn) (*(p) = 0)
typedef struct {
    void *settings, *settings_bus;
    void *notification_sleep_warning;
    bool session_is_active, lid_is_closed, screen_blanked;
    bool background_resume, screensaver_active, is_virtual_machine;
    bool show_sleep_warnings, battery_is_low;
    guint idle_blank_id, idle_sleep_id, idle_sleep_warning_id, idle_dim_id;
    GsdPowerActionType sleep_action_type;
    GsdPowerIdleMode current_idle_mode, previous_idle_mode;
    guint temporary_unidle_on_ac_id, user_active_id;
    void *up_client, *upower_kbd_proxy;
    GnomeIdleMonitor *idle_monitor;
    int kbd_brightness_old, kbd_brightness_pre_dim;
} GsdPowerManager;
typedef struct {
    bool active, resume_power_guard_active, suppress_power_button_release;
    bool lock_enabled;
    guint resume_power_guard_id, long_press_id;
    void *lockscreen_manager;
} PhoshScreenSaverManager;
static GsdPowerManager gsd;
static PhoshScreenSaverManager phosh;
static bool wake_on_resume, on_battery, session_known;
static GsmInhibitorFlag session_inhibitors;
static guint resume_timeout;
static int sleep_timeout_ac, sleep_timeout_battery;
static GsdPowerActionType action_ac, action_battery;
static bool running_under_gdm;
static guint next_watch;
static struct {
    bool present;
    guint interval;
    void (*callback)(GnomeIdleMonitor *, guint, gpointer);
    gpointer data;
} watches[256];
static int enables, blanks, wakes, inhibits, releases, idle_resets, sleep_requests, checks, failures;
static gboolean g_settings_get_boolean(void *settings, const char *key) {
    (void)settings;
    if (!strcmp(key, "wake-screen-on-resume")) return wake_on_resume;
    if (!strcmp(key, "idle-dim")) return true;
    if (!strcmp(key, "power-saver-profile-on-low-battery")) return true;
    abort();
}
static gboolean g_variant_get_boolean(GVariant *v) { return *v; }
static void enable_monitors(GsdPowerManager *m) { m->screen_blanked = false; enables++; }
static void disable_monitors(GsdPowerManager *m) { m->screen_blanked = true; }
static void notify_close_if_showing(void *p) { (void)p; }
static void inhibit_suspend(GsdPowerManager *m) { (void)m; inhibits++; }
static void uninhibit_suspend(GsdPowerManager *m) { (void)m; releases++; }
static gint g_settings_get_int(void *s, const char *key) {
    (void)s;
    if (!strcmp(key, "sleep-inactive-ac-timeout")) return sleep_timeout_ac;
    if (!strcmp(key, "sleep-inactive-battery-timeout")) return sleep_timeout_battery;
    if (!strcmp(key, "idle-brightness")) return 30;
    abort();
}
static guint g_settings_get_uint(void *s, const char *key) {
    (void)s;
    if (!strcmp(key, "background-resume-idle-timeout")) return resume_timeout;
    if (!strcmp(key, "idle-delay")) return 60;
    abort();
}
static GsdPowerActionType g_settings_get_enum(void *s, const char *key) {
    (void)s;
    if (!strcmp(key, "sleep-inactive-ac-type")) return action_ac;
    if (!strcmp(key, "sleep-inactive-battery-type")) return action_battery;
    abort();
}
static bool up_client_get_on_battery(void *c) { (void)c; return on_battery; }
static void do_power_action_type(GsdPowerManager *m, GsdPowerActionType a) {
    (void)m; if (a == GSD_POWER_ACTION_SUSPEND) sleep_requests++;
}
static gboolean idle_is_session_inhibited(GsdPowerManager *m, GsmInhibitorFlag f, gboolean *inhibited) {
    (void)m; *inhibited = (session_inhibitors & f) != 0; return session_known;
}
static const char *g_getenv(const char *name) { (void)name; return running_under_gdm ? "1" : NULL; }
static gboolean is_power_save_active(GsdPowerManager *m) { (void)m; return false; }
static void enable_power_saver(GsdPowerManager *m) { (void)m; }
static void disable_power_saver(GsdPowerManager *m) { (void)m; }
static void iio_proxy_maybe_claim_light(GsdPowerManager *m) { (void)m; }
static void show_sleep_warning(GsdPowerManager *m) { (void)m; }
static const char *idle_watch_id_to_string(GsdPowerManager *m, guint id) { (void)m; (void)id; return NULL; }
static void idle_triggered_idle_cb(GnomeIdleMonitor *, guint, gpointer);
static guint gnome_idle_monitor_add_idle_watch(GnomeIdleMonitor *m, guint interval,
        void (*fn)(GnomeIdleMonitor *, guint, gpointer), gpointer data, void *destroy) {
    (void)m; (void)destroy;
    if (++next_watch >= 256) abort();
    watches[next_watch].present=true;
    watches[next_watch].interval=interval;
    watches[next_watch].callback=fn;
    watches[next_watch].data=data;
    return next_watch;
}
static void gnome_idle_monitor_remove_watch(GnomeIdleMonitor *m, guint id) {
    (void)m; if (id >= 256) abort(); watches[id].present=false;
}
static guint interval(guint id) { return watches[id].present ? watches[id].interval : 0; }
static void fire(guint id) {
    if (watches[id].present && watches[id].callback)
        watches[id].callback(NULL, id, watches[id].data);
}
static void shell_brightness_set_dimming(GsdPowerManager *m, bool b) { (void)m; (void)b; }
static bool kbd_backlight_dim(GsdPowerManager *m, int i, GError **e) { (void)m; (void)i; (void)e; return true; }
static int upower_kbd_toggle(GsdPowerManager *m, GError **e) { (void)m; (void)e; return 0; }
static bool upower_kbd_set_brightness(GsdPowerManager *m, int i, GError **e) { (void)m; (void)i; (void)e; return true; }
static void g_clear_error(GError **e) { *e = NULL; }
static void g_error_free(GError *e) { (void)e; }
static void idle_became_active_cb(GnomeIdleMonitor *, guint, gpointer);
static guint gnome_idle_monitor_add_user_active_watch(GnomeIdleMonitor *m,
        void (*fn)(GnomeIdleMonitor *, guint, gpointer), gpointer p, void *d) {
    (void)m; (void)fn; (void)p; (void)d;
    if (++next_watch >= 256) abort();
    return next_watch;
}
static void handle_wake_up_screen(GsdPowerManager *m);
static void phosh_screen_saver_manager_wakeup_screen(PhoshScreenSaverManager *s) {
    (void)s; wakes++; handle_wake_up_screen(&gsd);
}
static void phosh_lockscreen_manager_set_locked(void *m, bool locked) { (void)m; (void)locked; }
static PhoshIdleManager *phosh_idle_manager_get_default(void) { return NULL; }
static void phosh_idle_manager_reset_timers(PhoshIdleManager *m) { (void)m; idle_resets++; }
static void phosh_screen_saver_manager_inhibit_suspend(PhoshScreenSaverManager *s) { (void)s; }
static void screen_saver_set_active(PhoshScreenSaverManager *s, bool active, bool lock) {
    (void)lock; s->active = active; blanks++;
}
static gboolean on_long_press(gpointer p) { (void)p; return false; }
static guint g_timeout_add_seconds(int delay, gboolean (*fn)(gpointer), gpointer p) {
    (void)delay; (void)fn; (void)p; return 10;
}
static guint g_timeout_add_seconds_once(int delay, void (*fn)(gpointer), gpointer p) {
    (void)delay; (void)fn; (void)p; return 11;
}
static void check(bool value, const char *label) {
    checks++; if (!value) { fprintf(stderr, "FAIL: %s\n", label); failures++; }
}
'''

CASES = r'''
static void reset(bool automatic, int mode) {
    gsd = (GsdPowerManager){.session_is_active=true, .current_idle_mode=mode, .kbd_brightness_old=-1, .kbd_brightness_pre_dim=-1};
    phosh = (PhoshScreenSaverManager){.active=true, .lock_enabled=true};
    wake_on_resume = automatic;
    gsd.screensaver_active=true;
    gsd.show_sleep_warnings=true;
    resume_timeout=0;
    on_battery=running_under_gdm=false;
    session_known=true; session_inhibitors=0;
    sleep_timeout_ac=sleep_timeout_battery=900;
    action_ac=action_battery=GSD_POWER_ACTION_SUSPEND;
    next_watch=0; memset(watches, 0, sizeof watches);
    enables=blanks=wakes=inhibits=releases=idle_resets=sleep_requests=0;
    idle_configure(&gsd);
}
static void prepare(void) {
    handle_suspend_actions(&gsd);
    on_logind_prepare_for_sleep(&phosh, true, NULL);
    check(gsd.screen_blanked && releases == 1, "prepare blanks and releases inhibitor");
}
static void resumed(bool gsd_first) {
    if (gsd_first) handle_resume_actions(&gsd);
    on_logind_prepare_for_sleep(&phosh, false, NULL);
    if (!gsd_first) handle_resume_actions(&gsd);
    check(inhibits == 1 && idle_resets == 1, "resume rearms inhibitors and idle timers");
}
static void press(void) {
    GVariant value=true;
    on_power_button_pressed(NULL, &value, &phosh);
}
static void release(void) {
    GVariant value=false;
    phosh.active=gsd.screen_blanked;
    on_power_button_pressed(NULL, &value, &phosh);
}
int main(void) {
    for (int mode=NORMAL; mode<=SLEEP; mode++) {
        for (int order=0; order<2; order++) {
            reset(false, mode); prepare(); resumed(order);
            check(gsd.screen_blanked && enables == 0 && wakes == 0,
                  "monitoring resume stays dark");
            on_resume_power_guard_expired(&phosh);
            check(gsd.screen_blanked && !phosh.resume_power_guard_active,
                  "guard timeout cannot wake or consume later input");
            reset(true, mode); prepare(); resumed(order);
            check(!gsd.screen_blanked && enables == 1, "default resume still unblanks");

            reset(false, mode); prepare(); press(); resumed(order); release();
            check(wakes == 1 && !gsd.screen_blanked && blanks == 0,
                  "queued Power before resume wakes once and release stays lit");
            check(!phosh.suppress_power_button_release && phosh.long_press_id == 0,
                  "queued Power release clears ownership and long press");

            reset(false, mode); prepare(); resumed(order); press(); release();
            check(wakes == 1 && !gsd.screen_blanked && blanks == 0,
                  "Power after resume wakes once and release stays lit");

            reset(false, mode); prepare(); resumed(order);
            handle_wake_up_screen(&gsd);
            check(!gsd.screen_blanked, "explicit shell wake works from every idle mode");
        }
    }
    reset(false, BLANK); gsd.lid_is_closed=true; handle_wake_up_screen(&gsd);
    check(enables == 0, "explicit request respects closed lid");
    reset(false, BLANK); gsd.session_is_active=false; handle_wake_up_screen(&gsd);
    check(enables == 0, "explicit request respects inactive session");
    reset(false, BLANK); prepare(); resumed(true);
    handle_wake_up_screen(&gsd); phosh.active=false; press(); release();
    check(!gsd.screen_blanked && blanks == 0 && phosh.long_press_id == 0,
          "activity arriving before Power dispatch cannot turn its release into blanking");
    reset(false, BLANK); prepare(); resumed(true);
    on_resume_power_guard_expired(&phosh);
    press(); idle_set_mode(&gsd, NORMAL); release();
    check(!gsd.screen_blanked && blanks == 0, "ordinary later Power retains presence wake");
    reset(false, NORMAL); phosh.active=false;
    press(); phosh.long_press_id=0; release();
    check(blanks == 0, "ordinary long press does not blank on release");
    for (int order=0; order<2; order++) {
        reset(false, SLEEP);
        for (int cycle=0; cycle<5; cycle++) {
            prepare(); resumed(order);
            check(gsd.current_idle_mode == BLANK && gsd.screen_blanked,
                  "completed idle suspend returns to a dark awake state");
            idle_set_mode_no_temp(&gsd, SLEEP);
            check(sleep_requests == cycle + 1,
                  "next idle timeout can request another suspend");
            inhibits=releases=idle_resets=0;
        }
        reset(false, SLEEP); prepare(); press(); resumed(order); release();
        check(gsd.previous_idle_mode == BLANK && !gsd.screen_blanked,
              "queued Power saves a blank state, not a completed suspend");
        temporary_unidle_done_cb(&gsd);
        check(gsd.screen_blanked && sleep_requests == 0,
              "explicit wake expiry cannot replay the completed suspend");
    }
    reset(false, SLEEP);
    handle_wake_up_screen(&gsd);
    check(gsd.temporary_unidle_on_ac_id != 0, "explicit wake installs a temporary activity timer");
    prepare(); resumed(true);
    check(gsd.temporary_unidle_on_ac_id == 0 && gsd.current_idle_mode == BLANK,
          "a new suspend cancels temporary activity from before sleep");
    reset(false, SLEEP); prepare(); press(); resumed(true); release();
    idle_became_active_cb(NULL, gsd.user_active_id, &gsd);
    check(gsd.temporary_unidle_on_ac_id == 0 && gsd.current_idle_mode == NORMAL,
          "real activity cancels temporary unidle and keeps the session awake");

    for (int battery=0; battery<2; battery++) {
        for (int order=0; order<2; order++) {
            reset(false, SLEEP); resume_timeout=15; on_battery=battery;
            prepare(); resumed(order);
            check(interval(gsd.idle_sleep_id) == 15000 && gsd.idle_sleep_warning_id == 0,
                  "background resume gets a short idle wait without a wake-producing warning");
            check(gsd.screen_blanked && gsd.current_idle_mode == BLANK,
                  "arming re-sleep leaves the display dark");
            guint old_sleep=gsd.idle_sleep_id;
            fire(old_sleep);
            check(sleep_requests == 1, "background idle event requests ordinary suspend");
            inhibits=releases=idle_resets=0; prepare(); resumed(order);
            check(interval(gsd.idle_sleep_id) == 15000,
                  "the next background return rearms the short idle wait");

            reset(false, SLEEP); resume_timeout=15; on_battery=battery;
            prepare(); press(); resumed(order); release();
            check(interval(gsd.idle_sleep_id) == 900000 && !gsd.background_resume,
                  "Power queued before resume retains the ordinary user idle timeout");
            reset(false, SLEEP); resume_timeout=15; on_battery=battery;
            prepare(); resumed(order); old_sleep=gsd.idle_sleep_id; press(); release();
            check(interval(gsd.idle_sleep_id) == 900000 && !gsd.background_resume,
                  "Power after resume restores the ordinary user idle timeout");
            fire(old_sleep);
            check(sleep_requests == 0, "cancelled background watch cannot suspend after Power");
            reset(false, SLEEP); resume_timeout=15; on_battery=battery;
            prepare(); resumed(order); old_sleep=gsd.idle_sleep_id;
            idle_became_active_cb(NULL, gsd.user_active_id, &gsd); fire(old_sleep);
            check(interval(gsd.idle_sleep_id) == 900000 && sleep_requests == 0 && !gsd.background_resume,
                  "real user activity restores the ordinary timeout and cancels stale events");
        }
    }
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    session_inhibitors=GSM_INHIBITOR_FLAG_SUSPEND; idle_configure(&gsd);
    check(gsd.idle_sleep_id == 0, "suspend inhibitor removes the background sleep watch");
    session_inhibitors=0; idle_configure(&gsd);
    check(interval(gsd.idle_sleep_id) == 15000, "removing inhibitor restores eligible background sleep");
    session_inhibitors=GSM_INHIBITOR_FLAG_IDLE; idle_configure(&gsd);
    check(interval(gsd.idle_sleep_id) == 900000, "idle inhibition prevents shortening even behind the lock screen");
    gsd.screensaver_active=false; idle_configure(&gsd);
    check(gsd.idle_sleep_id == 0, "unlocked idle inhibition retains native no-sleep behavior");
    reset(false, SLEEP); resume_timeout=15; session_known=false; prepare(); resumed(true);
    check(gsd.idle_sleep_id == 0, "unknown session state cannot arm background sleep");
    reset(false, SLEEP); resume_timeout=15; gsd.session_is_active=false; prepare(); resumed(true);
    check(gsd.idle_sleep_id == 0, "inactive session cannot arm background sleep");
    reset(false, SLEEP); resume_timeout=15; gsd.is_virtual_machine=true; prepare(); resumed(true);
    check(gsd.idle_sleep_id == 0, "resume policy preserves native VM suspend exclusion");
    for (int action=GSD_POWER_ACTION_NOTHING; action<=GSD_POWER_ACTION_LOGOUT; action++) {
        if (action == GSD_POWER_ACTION_SUSPEND) continue;
        reset(false, SLEEP); resume_timeout=15; action_ac=action; prepare(); resumed(true);
        check(action == GSD_POWER_ACTION_NOTHING ? gsd.idle_sleep_id == 0 : interval(gsd.idle_sleep_id) == 900000,
              "resume shortcut never substitutes for another configured power action");
    }
    reset(false, SLEEP); resume_timeout=15; sleep_timeout_ac=0; prepare(); resumed(true);
    check(gsd.idle_sleep_id == 0, "disabled automatic suspend stays disabled after a background wake");
    reset(false, SLEEP); resume_timeout=15; sleep_timeout_ac=5; prepare(); resumed(true);
    check(interval(gsd.idle_sleep_id) == 5000, "resume policy cannot lengthen a shorter ordinary timeout");
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    resume_timeout=0; engine_settings_key_changed_cb(NULL, "background-resume-idle-timeout", &gsd);
    check(interval(gsd.idle_sleep_id) == 900000 && !gsd.background_resume,
          "disabling background policy restores the ordinary timeout immediately");
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    wake_on_resume=true; engine_settings_key_changed_cb(NULL, "wake-screen-on-resume", &gsd);
    check(interval(gsd.idle_sleep_id) == 900000 && !gsd.background_resume,
          "enabling screen-on-resume retires the short background policy");
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    resume_timeout=25; engine_settings_key_changed_cb(NULL, "background-resume-idle-timeout", &gsd);
    check(interval(gsd.idle_sleep_id) == 25000, "changing the background interval replaces the idle watch");
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    action_ac=GSD_POWER_ACTION_NOTHING; engine_settings_key_changed_cb(NULL, "sleep-inactive-ac-type", &gsd);
    check(gsd.idle_sleep_id == 0, "GNOME automatic-suspend setting cancels a pending background sleep");
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    on_battery=true; action_battery=GSD_POWER_ACTION_NOTHING; idle_configure(&gsd);
    check(gsd.idle_sleep_id == 0, "source transition respects the new source's disabled policy");
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    set_temporary_unidle_on_ac(&gsd, TRUE);
    check(interval(gsd.idle_sleep_id) == 900000 && !gsd.background_resume,
          "explicit source or shell unidle restores the normal user policy");

    reset(false, SLEEP); prepare(); resumed(true);
    check(!gsd.background_resume && interval(gsd.idle_sleep_id) == 900000,
          "zero default does not enable a background sleep policy");
    reset(true, SLEEP); resume_timeout=15; prepare(); resumed(true);
    check(!gsd.background_resume && interval(gsd.idle_sleep_id) == 900000,
          "screen-on resume never arms the background shortcut");
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    guint pending=gsd.idle_sleep_id; session_known=false; idle_configure(&gsd); fire(pending);
    check(gsd.idle_sleep_id == 0 && sleep_requests == 0,
          "loss of session knowledge cancels an armed short idle watch");
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    pending=gsd.idle_sleep_id; session_known=false;
    idle_became_active_cb(NULL, gsd.user_active_id, &gsd); fire(pending);
    check(gsd.idle_sleep_id == 0 && sleep_requests == 0 && !gsd.background_resume,
          "activity with an unavailable session still cancels the short idle watch");
    reset(false, SLEEP); resume_timeout=15; prepare(); resumed(true);
    pending=gsd.idle_sleep_id; session_known=false; handle_wake_up_screen(&gsd); fire(pending);
    check(gsd.idle_sleep_id == 0 && sleep_requests == 0 && !gsd.background_resume,
          "explicit wake with an unavailable session cancels the short idle watch");
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gsd-source", type=Path, required=True)
    parser.add_argument("--phosh-source", type=Path, required=True)
    parser.add_argument("--patch-dir", type=Path, required=True)
    parser.add_argument("--baseline", action="store_true")
    parser.add_argument("--mutation", choices=["unconditional-resume", "missing-power-wake", "lost-release-guard", "stale-sleep-state", "retained-temporary-wake", "retained-background-policy", "background-warning", "ignore-suspend-inhibitor", "lengthen-short-timeout"])
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="phosh-resume-", dir="/dev/shm") as temp:
        root = Path(temp)
        with tarfile.open(args.gsd_source) as archive:
            member = next(m for m in archive.getmembers() if m.name.endswith("/plugins/power/gsd-power-manager.c"))
            target = root / "plugins/power/gsd-power-manager.c"
            target.parent.mkdir(parents=True)
            target.write_bytes(archive.extractfile(member).read())
            member = next(m for m in archive.getmembers() if m.name.endswith("/data/org.gnome.settings-daemon.plugins.power.gschema.xml.in"))
            target = root / "data/org.gnome.settings-daemon.plugins.power.gschema.xml.in"
            target.parent.mkdir()
            target.write_bytes(archive.extractfile(member).read())
        (root / "src").mkdir()
        (root / "src/screen-saver-manager.c").write_bytes((args.phosh_source / "src/screen-saver-manager.c").read_bytes())
        patches = ["phosh-resume-wake-key.patch"]
        if not args.baseline:
            patches += ["gsd-power-wake-screen-on-resume.patch", "phosh-explicit-power-wake.patch"]
        for name in patches:
            subprocess.run(["patch", "--batch", "--fuzz=0", "-p1", "-i", str((args.patch_dir / name).resolve())], cwd=root, check=True, capture_output=True)
        gsd = (root / "plugins/power/gsd-power-manager.c").read_text()
        phosh = (root / "src/screen-saver-manager.c").read_text()
        if args.mutation == "unconditional-resume":
            original = function(gsd, "handle_resume_actions")
            broken = original.replace('if (g_settings_get_boolean (manager->settings, "wake-screen-on-resume"))', "if (TRUE)")
            assert broken != original
            gsd = gsd.replace(original, broken)
        elif args.mutation == "missing-power-wake":
            original = function(phosh, "on_power_button_pressed")
            broken = original.replace("phosh_screen_saver_manager_wakeup_screen (self);", "(void)self;")
            assert broken != original
            phosh = phosh.replace(original, broken)
        elif args.mutation == "lost-release-guard":
            original = function(phosh, "on_power_button_pressed")
            broken = original.replace("self->suppress_power_button_release = TRUE;", "self->suppress_power_button_release = FALSE;")
            assert broken != original
            phosh = phosh.replace(original, broken)
        elif args.mutation == "stale-sleep-state":
            original = function(gsd, "handle_suspend_actions")
            broken = original.replace(
                "manager->current_idle_mode = GSD_POWER_IDLE_MODE_BLANK;",
                "(void)manager;")
            assert broken != original
            gsd = gsd.replace(original, broken)
        elif args.mutation == "retained-temporary-wake":
            original = function(gsd, "handle_suspend_actions")
            broken = original.replace("set_temporary_unidle_on_ac (manager, FALSE);", "(void)manager;")
            assert broken != original
            gsd = gsd.replace(original, broken)
        elif args.mutation == "retained-background-policy":
            broken = gsd.replace("clear_background_resume (manager);", "(void)manager;")
            assert broken != gsd
            gsd = broken
        elif args.mutation == "background-warning":
            broken = gsd.replace("if (!background_sleep &&", "if ((background_sleep || TRUE) &&")
            assert broken != gsd
            gsd = broken
        elif args.mutation == "ignore-suspend-inhibitor":
            broken = gsd.replace("if (!is_action_inhibited (manager, action_type))", "if (TRUE)")
            assert broken != gsd
            gsd = broken
        elif args.mutation == "lengthen-short-timeout":
            broken = gsd.replace("MIN (timeout_sleep, timeout_resume)", "timeout_resume")
            assert broken != gsd
            gsd = broken
        source = MOCKS
        for name in ["get_idle_inhibitors_for_action", "is_action_inhibited", "idle_set_mode",
                     "clear_idle_watch", "idle_configure", "clear_background_resume",
                     "temporary_unidle_done_cb", "set_temporary_unidle_on_ac",
                     "should_set_temporary_unidle_on_ac", "update_temporary_unidle_on_ac",
                     "idle_set_mode_no_temp", "idle_triggered_idle_cb", "idle_became_active_cb",
                     "engine_settings_key_changed_cb", "handle_suspend_actions",
                     "handle_resume_actions", "handle_wake_up_screen"]:
            if name == "clear_background_resume" and "\n" + name + " (" not in gsd:
                continue  # The pre-feature source has no caller of this helper.
            result_type = "gboolean" if name in ["is_action_inhibited", "temporary_unidle_done_cb", "should_set_temporary_unidle_on_ac"] else "void"
            if name == "get_idle_inhibitors_for_action":
                result_type = "GsmInhibitorFlag"
            source += "\nstatic " + result_type + "\n" + function(gsd, name) + "\n"
        for name in ["on_resume_power_guard_expired", "on_power_button_pressed", "on_logind_prepare_for_sleep"]:
            source += "\nstatic void\n" + function(phosh, name) + "\n"
        source += CASES
        (root / "callbacks.c").write_text(source)
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-unused-function", "-fsanitize=undefined", "-o", str(root / "callbacks"), str(root / "callbacks.c")], check=True)
        subprocess.run([str(root / "callbacks")], check=True)


if __name__ == "__main__":
    main()
