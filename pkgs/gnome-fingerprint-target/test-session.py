"""Exercise the real dialog's claim/release callbacks with delayed D-Bus replies."""

import os
from pathlib import Path
import shlex
import subprocess
import sys

source = Path(sys.argv[1]).read_text()


def function(name, result="void"):
    start = source.index(f"static {result}\n{name} (")
    end = source.index("\n}\n", start) + 3
    # References protect production async callbacks. The fixture lives on the stack.
    return (source[start:end].replace("g_object_ref (self)", "self")
                            .replace("g_object_unref", "fixture_unref"))


support = r'''
#include <gio/gio.h>
#define _(text) (text)
#define CC_FPRINTD_NAME "net.reactivated.Fprint"
#define CC_FPRINTD_DEVICE(object) (object)
#define DIALOG_STATE_DEVICES_LISTING (1 << 0)
#define DIALOG_STATE_DEVICE_CLAIMING (1 << 1)
#define DIALOG_STATE_DEVICE_CLAIMED (1 << 2)
#define DIALOG_STATE_DEVICE_PRINTS_LISTING (1 << 3)
#define DIALOG_STATE_DEVICE_RELEASING (1 << 4)
#define DIALOG_STATE_DEVICE_ENROLL_STARTING (1 << 5)
#define DIALOG_STATE_DEVICE_ENROLLING (1 << 6)
#define DIALOG_STATE_DEVICE_ENROLL_STOPPING (1 << 7)
#define DIALOG_STATE_DEVICE_DELETING (1 << 8)
#define DIALOG_STATE_DEVICE_VERIFY_STARTING (1 << 9)
#define DIALOG_STATE_DEVICE_VERIFYING (1 << 10)
#define DIALOG_STATE_DEVICE_VERIFY_STOPPING (1 << 11)
typedef GObject CcFprintdDevice;
typedef GObject ActUser;
typedef void GtkWidget;
typedef struct {
  GCancellable *cancellable;
  guint dialog_state, claim_retry_id, claim_retries;
  gboolean session_locked, session_state_known, release_on_lock;
  gboolean login_ready, login_locked, screen_blank, screen_state_known, session_signal_seen;
  gulong device_signal_id, device_name_owner_id, device_finger_status_id;
  gpointer device, manager, stack, prints_manager;
  GtkWidget *no_fingerprints_enrolled_page, *finger_selection_page;
  char *pending_finger;
} CcFingerprintDialog;
static void fixture_unref (CcFingerprintDialog *self) {}
/* The fixture lives on the stack; dropping its ref must not unref it. */
#undef g_clear_object
#define g_clear_object(pp) G_STMT_START { *(pp) = NULL; } G_STMT_END
G_DEFINE_AUTOPTR_CLEANUP_FUNC (CcFingerprintDialog, fixture_unref)
static GError *reply;
static guint claims, releases, stops, verify_stops, notifications;
static GSourceFunc timer;
static gpointer timer_data;
static void claim_device (CcFingerprintDialog *self);
static void release_device (CcFingerprintDialog *self);
static gpointer gtk_stack_get_visible_child (gpointer stack) { return stack; }
static void gtk_stack_set_visible_child (gpointer stack, gpointer child) {}
static void gtk_widget_set_sensitive (gpointer widget, gboolean sensitive) {}
static void disconnect_device_signals (CcFingerprintDialog *self) {}
static void update_prints_store (CcFingerprintDialog *self) {}
static void prepare_enrollment_target (CcFingerprintDialog *self) {}
static void target_failed (CcFingerprintDialog *self, GError *error) {}
static void maybe_start_identification (CcFingerprintDialog *self) {}
static const char *cc_fprintd_device_get_name (gpointer device) { return "Test reader"; }
static const char *dbus_error_to_human (gpointer self, GError *error) { return error->message; }
static void notify_error (gpointer self, const char *message) { notifications++; }
static void remove_dialog_state (CcFingerprintDialog *self, guint flags) { self->dialog_state &= ~flags; }
static gboolean add_dialog_state (CcFingerprintDialog *self, guint flags)
{
  if (self->dialog_state & flags) return FALSE;
  self->dialog_state |= flags;
  return TRUE;
}
static void cancel_button_clicked_cb (CcFingerprintDialog *self)
{
  stops++;
  self->dialog_state |= DIALOG_STATE_DEVICE_ENROLL_STOPPING;
}
static void cc_fprintd_device_call_claim_finish (gpointer object, gpointer res, GError **error)
{ if (reply) *error = g_error_copy (reply); }
static void cc_fprintd_device_call_release_finish (gpointer object, gpointer res, GError **error)
{ if (reply) *error = g_error_copy (reply); }
static void cc_fprintd_device_call_verify_stop_finish (gpointer object, gpointer res, GError **error)
{ if (reply) *error = g_error_copy (reply); }
static void cc_fprintd_device_call_verify_stop (gpointer device, GDBusCallFlags flags, gint timeout,
                                              GCancellable *cancellable, GAsyncReadyCallback cb, gpointer data)
{ g_assert_null (cancellable); verify_stops++; }
static void cc_fprintd_device_call_claim (gpointer device, const char *user,
                                        GDBusCallFlags flags, gint timeout,
                                        GCancellable *cancellable, GAsyncReadyCallback cb, gpointer data)
{ g_assert_null (cancellable); claims++; }
static void cc_fprintd_device_call_release (gpointer device, GDBusCallFlags flags, gint timeout,
                                          GCancellable *cancellable, GAsyncReadyCallback cb, gpointer data)
{ g_assert_null (cancellable); releases++; }
static ActUser *cc_fingerprint_manager_get_user (gpointer manager) { return manager; }
static const char *act_user_get_user_name (ActUser *user) { return "fixture"; }
#define g_signal_connect_object(...) ((gulong) 1)
static guint fixture_timeout (gint priority, guint interval, GSourceFunc callback,
                              gpointer data, gpointer destroy)
{
  g_assert_cmpuint (interval, ==, 250);
  timer = callback;
  timer_data = data;
  return 1;
}
static gboolean fixture_remove (guint id) { timer = NULL; return TRUE; }
#define g_timeout_add_full fixture_timeout
#define g_source_remove fixture_remove
'''

tests = r'''
int main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  GObject *device = g_object_new (G_TYPE_OBJECT, NULL);
  CcFingerprintDialog self = { .device = device, .manager = &self, .stack = &self, .prints_manager = &self };

  /* No Claim before the initial session state is known, or while locked. */
  claim_device (&self);
  g_assert_cmpuint (claims, ==, 0);
  session_active_changed (&self, TRUE);
  claim_device (&self);
  g_assert_cmpuint (claims, ==, 0);
  session_active_changed (&self, FALSE);
  g_assert_cmpuint (claims, ==, 1);
  claim_device_cb (device, NULL, &self);
  g_assert_true (self.dialog_state & DIALOG_STATE_DEVICE_CLAIMED);

  /* Waking the display must not reclaim a reader while the session is locked. */
  self.login_ready = self.screen_state_known = TRUE;
  self.login_locked = self.screen_blank = TRUE;
  update_session_state (&self);
  g_assert_cmpuint (releases, ==, 1);
  release_device_cb (device, NULL, &self);
  g_autoptr(GVariant) awake = g_variant_ref_sink (g_variant_new ("(b)", FALSE));
  screen_active_changed (NULL, NULL, NULL, NULL, NULL, awake, &self);
  g_assert_true (self.session_signal_seen);
  g_assert_true (self.session_locked);
  g_assert_cmpuint (claims, ==, 1);
  self.login_locked = FALSE;
  update_session_state (&self);
  g_assert_cmpuint (claims, ==, 2);
  claim_device_cb (device, NULL, &self);
  claims = 1;
  releases = 0;

  /* Idle modal releases exactly once; a quick unlock waits for that reply. */
  session_active_changed (&self, TRUE);
  session_active_changed (&self, TRUE);
  g_assert_cmpuint (releases, ==, 1);
  session_active_changed (&self, FALSE);
  g_assert_cmpuint (claims, ==, 1);
  release_device_cb (device, NULL, &self);
  g_assert_cmpuint (claims, ==, 2);
  claim_device_cb (device, NULL, &self);

  /* Lock during Claim: its late success is released without exposing controls. */
  self.dialog_state = DIALOG_STATE_DEVICE_CLAIMING;
  session_active_changed (&self, TRUE);
  claim_device_cb (device, NULL, &self);
  g_assert_cmpuint (releases, ==, 2);
  release_device_cb (device, NULL, &self);
  g_assert_false (self.dialog_state & DIALOG_STATE_DEVICE_CLAIMED);
  g_assert_cmpuint (claims, ==, 2);

  /* Lock during a scan drains EnrollStop before handing over the reader. */
  self.dialog_state = DIALOG_STATE_DEVICE_CLAIMED | DIALOG_STATE_DEVICE_ENROLLING;
  session_active_changed (&self, TRUE);
  g_assert_cmpuint (stops, ==, 1);
  g_assert_cmpuint (releases, ==, 2);
  self.dialog_state &= ~(DIALOG_STATE_DEVICE_ENROLLING | DIALOG_STATE_DEVICE_ENROLL_STOPPING);
  release_device (&self);
  g_assert_cmpuint (releases, ==, 3);
  release_device_cb (device, NULL, &self);

  /* A failed pre-lock Claim must not leave release_on_lock blocking retries. */
  self.dialog_state = DIALOG_STATE_DEVICE_CLAIMING;
  session_active_changed (&self, TRUE);
  session_active_changed (&self, FALSE);
  reply = g_dbus_error_new_for_dbus_error (CC_FPRINTD_NAME ".Error.AlreadyInUse", "Busy");
  claim_device_cb (device, NULL, &self);
  g_assert_nonnull (timer);
  g_assert_false (self.release_on_lock);
  g_assert_cmpuint (claims, ==, 2);
  timer (timer_data);
  g_assert_cmpuint (claims, ==, 3);
  g_clear_error (&reply);
  claim_device_cb (device, NULL, &self);

  /* Lock-screen cleanup contention is retried, but never while locked. */
  self.dialog_state = DIALOG_STATE_DEVICE_CLAIMING;
  self.claim_retries = 2;
  reply = g_dbus_error_new_for_dbus_error (CC_FPRINTD_NAME ".Error.AlreadyInUse", "Busy");
  claim_device_cb (device, NULL, &self);
  g_assert_cmpuint (self.claim_retries, ==, 1);
  session_active_changed (&self, TRUE);
  g_assert_null (timer);
  g_assert_cmpuint (self.claim_retry_id, ==, 0);
  g_clear_error (&reply);

  /* Returning to device selection must not strand the next reader's Claim. */
  self.dialog_state = DIALOG_STATE_DEVICE_CLAIMED;
  self.session_locked = FALSE;
  self.release_on_lock = FALSE;
  release_device (&self);
  g_assert_cmpuint (releases, ==, 4);
  GObject *other = g_object_new (G_TYPE_OBJECT, NULL);
  self.device = other;
  release_device_cb (device, NULL, &self);
  g_assert_cmpuint (claims, ==, 4);
  g_assert_false (self.dialog_state & DIALOG_STATE_DEVICE_RELEASING);

  /* A late Claim on the old reader is released before claiming the new one. */
  claim_device_cb (device, NULL, &self);
  g_assert_cmpuint (releases, ==, 5);
  g_assert_cmpuint (claims, ==, 4);
  release_device_cb (device, NULL, &self);
  g_assert_cmpuint (claims, ==, 5);
  g_object_unref (other);

  /* Closing during Claim releases a late success instead of leaking ownership. */
  self.device = NULL;
  self.manager = NULL;
  claim_device_cb (device, NULL, &self);
  g_assert_cmpuint (releases, ==, 6);
  release_device_cb (device, NULL, &self);
  g_assert_cmpuint (claims, ==, 5);
  g_assert_cmpuint (notifications, ==, 0);

  /* Upstream identification must also finish before the reader is released. */
  self.device = device;
  self.manager = &self;
  self.dialog_state = DIALOG_STATE_DEVICE_CLAIMED | DIALOG_STATE_DEVICE_VERIFYING;
  session_active_changed (&self, TRUE);
  g_assert_cmpuint (verify_stops, ==, 1);
  g_assert_cmpuint (releases, ==, 6);
  identification_stop_cb (device, NULL, &self);
  g_assert_cmpuint (releases, ==, 7);
  release_device_cb (device, NULL, &self);
  g_object_unref (device);
  g_print ("PASS: lock, scan cleanup, delayed claims, unlock contention and closed modal\n");
  return 0;
}
'''

Path("session-test.c").write_text(
    support
    + function("release_device_cb") + function("release_device")
    + function("identification_stop_cb") + function("stop_identification")
    + function("retry_claim", "gboolean") + function("session_active_changed")
    + function("claim_device_cb") + function("claim_device")
    + function("update_session_state") + function("screen_state_changed")
    + function("screen_active_changed")
    + tests
)

flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True)
subprocess.run(
    shlex.split(os.environ.get("CC", "cc"))
    + ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "session-test.c", "-o", "session-test"]
    + shlex.split(flags), check=True,
)
subprocess.run(["./session-test"], check=True)
