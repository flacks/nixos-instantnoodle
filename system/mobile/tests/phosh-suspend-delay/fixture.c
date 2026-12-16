/* Exercise the production lock, display and login callbacks on a private bus.
 * Pass real pipe descriptors so the server can see when the client releases
 * each delay, including any descriptors overwritten by subsequent resumes.
 */
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <unistd.h>
#include "login.h"
#include "screen.h"

typedef struct
{
  GObject parent;
  gboolean locked;
} PhoshLockscreenManager;
typedef GObjectClass PhoshLockscreenManagerClass;
G_DEFINE_TYPE (PhoshLockscreenManager, mock_lock, G_TYPE_OBJECT)
static GParamSpec *locked_prop;
static void
mock_lock_get (GObject *obj, guint n, GValue *result, GParamSpec *spec)
{
  g_value_set_boolean (result, ((PhoshLockscreenManager *)obj)->locked);
}

static void
mock_lock_class_init (PhoshLockscreenManagerClass *c)
{
  c->get_property = mock_lock_get;
  locked_prop = g_param_spec_boolean ("locked", "", "", FALSE,
                                      G_PARAM_READABLE | G_PARAM_EXPLICIT_NOTIFY);
  g_object_class_install_property (c, 1, locked_prop);
}

static void
mock_lock_init (PhoshLockscreenManager *p)
{
}

typedef GObject PhoshBrightnessManager;
typedef GObject PhoshDBusLoginSession;
typedef GObject PhoshSessionPresence;
typedef GObject PhoshIdleManager;
typedef GObject PhoshMonitor;
typedef int PhoshMonitorPowerSaveMode;
#define PHOSH_MONITOR_POWER_SAVE_MODE_OFF 0
#define PHOSH_IS_MONITOR G_IS_OBJECT

#include "production-struct.inc"
G_DEFINE_AUTOPTR_CLEANUP_FUNC (PhoshScreenSaverManager, g_object_unref)
typedef PhoshDBusScreenSaverSkeletonClass PhoshScreenSaverManagerClass;
#define PHOSH_SCREEN_SAVER_MANAGER(x) ((PhoshScreenSaverManager *)(x))
#define PHOSH_IS_SCREEN_SAVER_MANAGER(x)                                                         \
  (G_TYPE_CHECK_INSTANCE_TYPE ((x), phosh_screen_saver_manager_get_type ()))
G_DEFINE_TYPE (PhoshScreenSaverManager, phosh_screen_saver_manager,
               PHOSH_DBUS_TYPE_SCREEN_SAVER_SKELETON)
enum
{
  PROP_ZERO,
  PROP_ACTIVE,
  PROP_LAST_PROP
};
static GParamSpec *props[PROP_LAST_PROP];
#define SCREEN_SAVER_DBUS_NAME "org.gnome.ScreenSaver"

static void
lockscreen_idle_configure (PhoshScreenSaverManager *self)
{
}

static void
lockscreen_idle_clear (PhoshScreenSaverManager *self)
{
}

static void
arm_lock_delay_timer (PhoshScreenSaverManager *self, gboolean a, gboolean l)
{
}

static void
unarm_lock_delay_timer (PhoshScreenSaverManager *self, const char *why)
{
}

static int
phosh_monitor_get_power_save_mode (PhoshMonitor *p)
{
  return GPOINTER_TO_INT (g_object_get_data (p, "mode"));
}

static void
phosh_lockscreen_manager_set_locked (PhoshLockscreenManager *p, gboolean locked)
{
  g_assert_nonnull (p);
  if (p->locked == locked)
    return;
  p->locked = locked;
  g_object_notify_by_pspec (G_OBJECT (p), locked_prop);
}

static gboolean
phosh_lockscreen_manager_get_locked (PhoshLockscreenManager *p)
{
  return p->locked;
}

static PhoshIdleManager *
phosh_idle_manager_get_default (void)
{
  return NULL;
}

static void
phosh_idle_manager_reset_timers (PhoshIdleManager *p)
{
}

static int observed_failure;
static void
phosh_async_error_warn (GError *e, const char *reason)
{
  if (g_error_matches (e, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED))
    {
      observed_failure++;
      return;
    }
  if (!g_error_matches (e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_error ("%s: %s", reason, e->message);
}

static gboolean
phosh_clear_fd (int *fd, GError **e)
{
  return g_clear_fd (fd, e);
}
#define phosh_dbus_login_session_call_set_locked_hint(...) g_assert_not_reached ()
/* Count calls at the generated GIO boundary. Keep the actual RPC, including
 * descriptor transfer and cancellation, and wait for delivery instead of
 * relying on a particular D-Bus round-trip time on the build machine. */
static unsigned issued, completed;
#define phosh_dbus_login_manager_call_inhibit(...) \
  (issued++, phosh_dbus_login_manager_call_inhibit (__VA_ARGS__))
#define phosh_dbus_login_manager_call_inhibit_finish(...) \
  (completed++, phosh_dbus_login_manager_call_inhibit_finish (__VA_ARGS__))
#include "production.inc"

static void
getprop (GObject *o, guint n, GValue *v, GParamSpec *pspec)
{
  g_assert_cmpuint (n, ==, PROP_ACTIVE);
  g_value_set_boolean (v, PHOSH_SCREEN_SAVER_MANAGER (o)->active);
}

static void
phosh_screen_saver_manager_class_init (PhoshScreenSaverManagerClass *klass)
{
  GObjectClass *oc = G_OBJECT_CLASS (klass);
  oc->get_property = getprop;
  oc->dispose = phosh_screen_saver_manager_dispose;
  props[PROP_ACTIVE] = g_param_spec_boolean ("active", "", "", FALSE,
                                             G_PARAM_READABLE | G_PARAM_EXPLICIT_NOTIFY);
  g_object_class_install_properties (oc, PROP_LAST_PROP, props);
}

static void
phosh_screen_saver_manager_init (PhoshScreenSaverManager *s)
{
  s->inhibit_suspend_fd = s->inhibit_pwr_btn_fd = -1;
  s->cancel = g_cancellable_new ();
  s->lockscreen_manager = g_object_new (mock_lock_get_type (), NULL);
  s->primary_monitor = g_object_new (G_TYPE_OBJECT, NULL);
}

static PhoshDBusLoginManager *server;
static GDBusConnection *server_bus, *client_bus;
static GQueue requests = G_QUEUE_INIT;
static int read_fds[32], n_reads, signal_count;
static gboolean delaying;
static int failures;
/* The test process also has a hard deadline in test.py. */
static void
settle (void)
{
  while (completed + g_queue_get_length (&requests) < issued)
    g_main_context_iteration (NULL, TRUE);
}

static int
held (void)
{
  int count = 0;
  for (int i = 0; i < n_reads; i++)
    {
      struct pollfd p = { .fd = read_fds[i], .events = POLLIN };
      g_assert_cmpint (poll (&p, 1, 0), >=, 0);
      if (!(p.revents & POLLHUP))
        count++;
    }
  return count;
}

static void
assert_held (const char *phase, int expected)
{
  settle ();
  /* The bus may briefly own the last copy while completing a cancelled RPC. */
  gint64 deadline = g_get_monotonic_time () + G_TIME_SPAN_SECOND;
  while (held () > expected && g_get_monotonic_time () < deadline)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  int actual = held ();
  if (actual != expected)
    failures++;
  g_print ("%s wanted=%d held=%d issued=%d\n", phase, expected, actual, n_reads);
}

static void
reply_one (void)
{
  GDBusMethodInvocation *call = g_queue_pop_head (&requests);
  g_assert_nonnull (call);
  int pair[2];
  g_assert_cmpint (pipe (pair), ==, 0);
  g_assert_cmpint (n_reads, <, G_N_ELEMENTS (read_fds));
  read_fds[n_reads++] = pair[0];
  g_autoptr (GUnixFDList) fds = g_unix_fd_list_new ();
  int idx = g_unix_fd_list_append (fds, pair[1], NULL);
  g_assert_cmpint (idx, ==, 0);
  close (pair[1]);
  phosh_dbus_login_manager_complete_inhibit (server, call, fds, g_variant_new_handle (idx));
}

static gboolean
on_inhibit (PhoshDBusLoginManager *unused, GDBusMethodInvocation *call, GUnixFDList *incoming,
            const char *what, const char *who, const char *why, const char *mode, gpointer data)
{
  g_assert_cmpstr (what, ==, "sleep");
  g_assert_cmpstr (mode, ==, "delay");
  g_assert_cmpstr (why, ==, "Phosh handling suspend");
  g_queue_push_tail (&requests, g_object_ref (call));
  if (!delaying)
    reply_one ();
  return TRUE;
}

static GDBusConnection *
private_connection (const char *address)
{
  g_assert_nonnull (address);
  return g_dbus_connection_new_for_address_sync (
      address,
      G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT
          | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
      NULL, NULL, NULL);
}

static void
count_signal (PhoshDBusLoginManager *p, gboolean suspending, gpointer data)
{
  signal_count++;
}

static void
signal_sleep (gboolean suspending)
{
  int old = signal_count;
  phosh_dbus_login_manager_emit_prepare_for_sleep (server, suspending);
  while (signal_count == old)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpint (signal_count, ==, old + 1);
  settle ();
}

static void
panel (PhoshScreenSaverManager *s, gboolean on)
{
  g_object_set_data (s->primary_monitor, "mode", GINT_TO_POINTER (on ? 1 : 0));
  on_primary_monitor_power_mode_changed (s, NULL, s->primary_monitor);
  settle ();
}

static PhoshScreenSaverManager *
setup (const char *address)
{
  server_bus = private_connection (address);
  client_bus = private_connection (address);
  g_assert_nonnull (server_bus);
  g_assert_nonnull (client_bus);
  const char *path = "/org/freedesktop/login1";
  server = phosh_dbus_login_manager_skeleton_new ();
  g_signal_connect (server, "handle-inhibit", G_CALLBACK (on_inhibit), NULL);
  g_assert_true (g_dbus_interface_skeleton_export (G_DBUS_INTERFACE_SKELETON (server), server_bus,
                                                   path, NULL));
  PhoshScreenSaverManager *s = g_object_new (phosh_screen_saver_manager_get_type (), NULL);
  g_assert_true (g_dbus_interface_skeleton_export (G_DBUS_INTERFACE_SKELETON (s), client_bus,
                                                   "/org/gnome/ScreenSaver", NULL));
  s->logind_manager_proxy = phosh_dbus_login_manager_proxy_new_sync (
      client_bus, G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES,
      g_dbus_connection_get_unique_name (server_bus), path, NULL, NULL);
  g_assert_nonnull (s->logind_manager_proxy);
  g_signal_connect_swapped (s->logind_manager_proxy, "prepare-for-sleep",
                            G_CALLBACK (on_logind_prepare_for_sleep), s);
  g_signal_connect (s->logind_manager_proxy, "prepare-for-sleep", G_CALLBACK (count_signal),
                    NULL);
  g_signal_connect_object (s->lockscreen_manager, "notify::locked",
                           G_CALLBACK (on_lockscreen_manager_locked_changed), s,
                           G_CONNECT_SWAPPED);
  REPLAY_START (s); /* generated from the exact service-connection hook */
  settle ();
  return s;
}

int
main (int argc, char **argv)
{
  g_assert_cmpint (argc, ==, 2);
  gboolean late = !strcmp (argv[1], "delayed-blank"),
           dispose = !strcmp (argv[1], "delayed-dispose");
  gboolean transient = !strcmp (argv[1], "error-then-recover");
  delaying = late || dispose || transient;
  /* GTestDBus supplies an isolated configuration even without /etc/dbus-1. */
  g_autoptr (GTestDBus) bus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (bus);
  PhoshScreenSaverManager *s = setup (g_test_dbus_get_bus_address (bus));
  if (transient)
    {
      g_assert_cmpint (g_queue_get_length (&requests), ==, 1);
      GDBusMethodInvocation *c = g_queue_pop_head (&requests);
      g_dbus_method_invocation_return_dbus_error (c, "org.freedesktop.DBus.Error.AccessDenied",
                                                  "Injected replay error");
      assert_held ("failed acquire", 0);
      g_assert_cmpint (observed_failure, ==, 1);
      delaying = FALSE;
      signal_sleep (TRUE);
      panel (s, FALSE);
      signal_sleep (FALSE);
      panel (s, TRUE);
      assert_held ("later visible entry after a failed acquire", 1);
      panel (s, FALSE);
      assert_held ("blank after recovery", 0);
      g_object_unref (s);
    }
  else if (late || dispose)
    {
      g_assert_cmpint (g_queue_get_length (&requests), ==, 1);
      if (late)
        {
          signal_sleep (TRUE);
          g_assert_true (phosh_lockscreen_manager_get_locked (s->lockscreen_manager));
          panel (s, FALSE);
        }
      else
        {
          /* Keep an owning reference through the delayed response. */
          g_object_run_dispose (G_OBJECT (s));
        }
      reply_one ();
      assert_held (late ? "late reply after lock and panel-off" : "late reply after dispose", 0);
      g_object_unref (s);
    }
  else if (!strcmp (argv[1], "dark"))
    {
      assert_held ("startup visible", 1);
      phosh_lockscreen_manager_set_locked (s->lockscreen_manager, TRUE);
      panel (s, FALSE);
      assert_held ("initial lock and panel-off", 0);
      for (int i = 0; i < 3; i++)
        {
          signal_sleep (TRUE);
          g_assert_true (phosh_lockscreen_manager_get_locked (s->lockscreen_manager));
          assert_held ("dark PrepareForSleep(true)", 0);
          signal_sleep (FALSE);
          assert_held ("dark PrepareForSleep(false)", 0);
        }
      g_object_unref (s);
      assert_held ("disposed", 0);
    }
  else if (!strcmp (argv[1], "dark-unlocked"))
    {
      assert_held ("startup visible", 1);
      panel (s, FALSE);
      g_assert_false (phosh_lockscreen_manager_get_locked (s->lockscreen_manager));
      assert_held ("dark while lock is pending", 1);
      signal_sleep (TRUE);
      g_assert_true (phosh_lockscreen_manager_get_locked (s->lockscreen_manager));
      assert_held ("dark and now locked", 0);
      signal_sleep (FALSE);
      assert_held ("still dark and locked after resume", 0);
      phosh_lockscreen_manager_set_locked (s->lockscreen_manager, FALSE);
      assert_held ("unlock from dark", 1);
      g_object_unref (s);
      assert_held ("disposed", 0);
    }
  else if (!strcmp (argv[1], "inflight"))
    {
      assert_held ("startup visible", 1);
      signal_sleep (TRUE);
      panel (s, FALSE);
      assert_held ("locked and dark", 0);
      delaying = TRUE;
      signal_sleep (FALSE);
      panel (s, TRUE);
      /* Drive dark/lit transitions while the first request is outstanding. */
      panel (s, FALSE);
      panel (s, TRUE);
      g_print ("visible pending requests wanted=1 actual=%u\n", g_queue_get_length (&requests));
      if (g_queue_get_length (&requests) != 1)
        failures++;
      delaying = FALSE;
      while (!g_queue_is_empty (&requests))
        reply_one ();
      assert_held ("late reply, now visible and needs protection", 1);
      panel (s, FALSE);
      assert_held ("final blank", 0);
      g_object_unref (s);
      assert_held ("disposed", 0);
    }
  else if (!strcmp (argv[1], "visible"))
    {
      assert_held ("startup visible", 1);
      g_assert_false (phosh_lockscreen_manager_get_locked (s->lockscreen_manager));
      signal_sleep (TRUE);
      g_assert_true (phosh_lockscreen_manager_get_locked (s->lockscreen_manager));
      assert_held ("lock requested before monitor blanks", 1);
      panel (s, FALSE);
      assert_held ("monitor blank", 0);
      signal_sleep (FALSE);
      panel (s, TRUE);
      assert_held ("visible again", 1);
      signal_sleep (TRUE);
      g_assert_true (phosh_lockscreen_manager_get_locked (s->lockscreen_manager));
      assert_held ("second lock request before monitor blanks", 1);
      panel (s, FALSE);
      assert_held ("second blank", 0);
      g_object_unref (s);
      assert_held ("disposed", 0);
    }
  else
    {
      g_error ("unknown scenario");
    }
  for (int i = 0; i < n_reads; i++)
    close (read_fds[i]);
  g_dbus_interface_skeleton_unexport (G_DBUS_INTERFACE_SKELETON (server));
  g_clear_object (&server);
  g_dbus_connection_close_sync (client_bus, NULL, NULL);
  g_dbus_connection_close_sync (server_bus, NULL, NULL);
  g_clear_object (&client_bus);
  g_clear_object (&server_bus);
  g_test_dbus_down (bus);
  return failures ? 1 : 0;
}
