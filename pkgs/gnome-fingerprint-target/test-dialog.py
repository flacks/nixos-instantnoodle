"""Compile the patched enrollment callbacks against controlled D-Bus replies.

The harness replaces only the service and UI boundaries. Production callback
bodies are extracted from the pinned Settings source, rather than duplicated.
"""

import os
from pathlib import Path
import shlex
import subprocess
import sys


source = Path(sys.argv[1]).read_text()


def function(name):
    start = source.index("static void\n" + name + " (")
    end = source.index("\n}\n", start) + 3
    return source[start:end]


support = r'''
#include <gio/gio.h>
#include <float.h>
#define C_(context, text) (text)
#define GTK_WIDGET(object) (object)
#define _(text) (text)
#define CC_FPRINTD_NAME "net.reactivated.Fprint"
#define CC_FPRINTD_DEVICE(object) (object)
#define DIALOG_STATE_DEVICE_ENROLLING (1 << 0)
#define DIALOG_STATE_DEVICE_ENROLL_STARTING (1 << 1)
#define DIALOG_STATE_DEVICE_ENROLL_STOPPING (1 << 2)
#define DIALOG_STATE_DEVICE_CLAIMED (1 << 3)
#define DIALOG_STATE_DEVICE_CLAIMING (1 << 4)
#define DIALOG_STATE_DEVICE_RELEASING (1 << 5)
typedef GObject CcFprintdDevice;
typedef GObject CcFingerprintTarget;
typedef void GtkWidget;
#define CC_FINGERPRINT_TARGET(object) (object)
typedef struct {
  guint dialog_state;
  gboolean enroll_submitted;
  gboolean session_locked, session_state_known, session_signal_seen, release_on_lock;
  guint claim_retry_id, claim_retries;
  guint enroll_stages_passed, enroll_stage_passed_id;
  double enroll_progress;
  gpointer cancel_button, done_button;
  gpointer device, manager, stack, prints_manager, enrollment_view, target;
  GtkWidget *no_fingerprints_enrolled_page, *finger_selection_page;
  gpointer progress_bar, enroll_result_image, enroll_message, enroll_result_message;
  gpointer enroll_result_icon, add_finger_button, verify_state_menu_button, verify_state_image;
  gboolean finger_on_reader;
  char *pending_finger;
  GCancellable *cancellable;
} CcFingerprintDialog;
/* The production async call owns a reference; this stack fixture stays alive
 * for the entire callback. Object lifetime is covered by the native build. */
static void fixture_unref (CcFingerprintDialog *self) {}
G_DEFINE_AUTOPTR_CLEANUP_FUNC (CcFingerprintDialog, fixture_unref)
typedef struct { CcFingerprintDialog *self; guint flags; } DialogStateRemover;
static DialogStateRemover *auto_state_remover (CcFingerprintDialog *self, guint flags)
{
  DialogStateRemover *remover = g_new (DialogStateRemover, 1);
  *remover = (DialogStateRemover) { self, flags };
  return remover;
}
static void remove_state (DialogStateRemover *remover)
{
  remover->self->dialog_state &= ~remover->flags;
  g_free (remover);
}
G_DEFINE_AUTOPTR_CLEANUP_FUNC (DialogStateRemover, remove_state)
static guint notifications, updates, stop_calls, target_closes, cleanup_starts;
static guint release_calls, claim_calls;
static void claim_device (CcFingerprintDialog *self) { claim_calls++; }
static void release_device (CcFingerprintDialog *self)
{
  if (!(self->dialog_state & (DIALOG_STATE_DEVICE_ENROLLING | DIALOG_STATE_DEVICE_ENROLL_STOPPING)) &&
      (self->dialog_state & DIALOG_STATE_DEVICE_CLAIMED))
    release_calls++;
}
static void cancel_button_clicked_cb (CcFingerprintDialog *self);
static void stop_identification (CcFingerprintDialog *self) {}

static gpointer visible;
static gpointer gtk_stack_get_visible_child (gpointer stack) { return visible; }
static GError *reply;
static void cc_fprintd_device_call_enroll_stop_finish (gpointer object, gpointer res, GError **error)
{ if (reply) *error = g_error_copy (reply); }
static const char *cc_fprintd_device_get_name (gpointer device) { return "Test reader"; }
static const char *dbus_error_to_human (gpointer self, GError *error) { return error->message; }
static void notify_error (gpointer self, const char *message) { notifications++; }
static void gtk_widget_set_sensitive (gpointer widget, gboolean sensitive) {}
static void update_prints_store (CcFingerprintDialog *self) {}
static void gtk_widget_set_visible (gpointer widget, gboolean visible) {}
static void gtk_progress_bar_set_fraction (gpointer bar, gdouble fraction) {}
static void adw_status_page_set_title (gpointer page, const char *title) {}
static void gtk_stack_set_visible_child (gpointer stack, gpointer child) { visible = child; }
static void cc_fingerprint_manager_update_state (gpointer manager, gpointer a, gpointer b) { updates++; }
static void clear_target (CcFingerprintDialog *self)
{
  self->target = NULL;
  g_clear_pointer (&self->pending_finger, g_free);
  target_closes++;
}
static void cc_fingerprint_target_begin_cleanup (gpointer target) { cleanup_starts++; }
static void remove_dialog_state (CcFingerprintDialog *self, guint flags) { self->dialog_state &= ~flags; }
static gboolean add_dialog_state (CcFingerprintDialog *self, guint flags)
{
  if (self->dialog_state & flags)
    return FALSE;
  self->dialog_state |= flags;
  return TRUE;
}
static void cc_fprintd_device_call_enroll_stop (gpointer device, GDBusCallFlags flags, gint timeout,
                                              GCancellable *cancellable,
                                              GAsyncReadyCallback callback, gpointer data)
{
  g_assert_null (cancellable); /* The mask waits for the real reply, even if the UI closes. */
  stop_calls++;
}

static guint start_calls;
static gboolean target_ready;
static void enroll_start_cb (GObject *object, GAsyncResult *result, gpointer data) {}
static void cc_fprintd_device_call_enroll_start (gpointer device, const char *finger_id,
                                               GDBusCallFlags flags, gint timeout, GCancellable *cancellable,
                                               GAsyncReadyCallback callback, gpointer data)
{
  g_assert_cmpstr (finger_id, ==, "right-index-finger");
  start_calls++;
}
static gboolean cc_fingerprint_target_prepare_finish (CcFingerprintTarget *target,
                                                      GAsyncResult *result, GError **error)
{
  if (!target_ready)
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Target unavailable");
  return target_ready;
}


typedef enum { ENROLL_STATE_NORMAL, ENROLL_STATE_RETRY, ENROLL_STATE_SUCCESS,
               ENROLL_STATE_WARNING, ENROLL_STATE_ERROR, ENROLL_STATE_COMPLETED } EnrollState;
static guint reported_stages;
static char *feedback;
static EnrollState feedback_state;
static guint cc_fprintd_device_get_num_enroll_stages (gpointer device) { return reported_stages; }
static const char *cc_fprintd_device_get_scan_type (gpointer device) { return "press"; }
static const char *enroll_result_str_to_msg (const char *result, gboolean swipe) { return "Retry"; }
static gboolean stage_passed_timeout_cb (gpointer self) { return G_SOURCE_REMOVE; }
static void gtk_widget_grab_focus (gpointer widget) {}
static void set_enroll_result_message (CcFingerprintDialog *self, EnrollState state, const char *message)
{
  g_free (feedback);
  feedback = g_strdup (message);
  feedback_state = state;
}

'''

tests = r'''
int main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  GObject *device = g_object_new (G_TYPE_OBJECT, NULL);
  CcFingerprintDialog self = {
    .device = device, .prints_manager = &self,
    .dialog_state = DIALOG_STATE_DEVICE_ENROLLING | DIALOG_STATE_DEVICE_ENROLL_STARTING |
                    DIALOG_STATE_DEVICE_ENROLL_STOPPING,
    .enroll_submitted = TRUE,
    .cancellable = g_cancellable_new (),
  };

  /* A second Cancel must not cancel the already pending EnrollStop reply. */
  g_autoptr(GCancellable) pending = g_object_ref (self.cancellable);
  cancel_button_clicked_cb (&self);
  g_assert_true (self.cancellable == pending);
  g_assert_false (g_cancellable_is_cancelled (self.cancellable));
  g_assert_cmpuint (stop_calls, ==, 0);

  reply = g_dbus_error_new_for_dbus_error (CC_FPRINTD_NAME ".Error.NoActionInProgress", "Already stopped");
  enroll_stop_cb (device, NULL, &self);
  g_assert_cmpuint (notifications, ==, 0);
  g_assert_cmpuint (updates, ==, 1);
  g_assert_cmpuint (self.dialog_state, ==, 0);
  g_assert_false (self.enroll_submitted);
  g_assert_true (visible == self.prints_manager);
  g_clear_error (&reply);

  /* Actual service failures must remain visible. */
  self.dialog_state = DIALOG_STATE_DEVICE_ENROLLING | DIALOG_STATE_DEVICE_ENROLL_STOPPING;
  reply = g_dbus_error_new_for_dbus_error (CC_FPRINTD_NAME ".Error.Internal", "Transport failed");
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "*Stopping enrollment*failed*");
  enroll_stop_cb (device, NULL, &self);
  g_test_assert_expected_messages ();
  g_assert_cmpuint (notifications, ==, 1);
  g_assert_cmpuint (updates, ==, 1);
  g_assert_cmpuint (self.dialog_state, ==, 0);
  g_clear_error (&reply);

  /* Keep the mask until the service acknowledges cancellation and cleanup. */
  self.dialog_state = DIALOG_STATE_DEVICE_ENROLLING;
  self.enroll_submitted = TRUE;
  self.target = &self;
  target_closes = 0;
  cancel_button_clicked_cb (&self);
  g_assert_cmpuint (stop_calls, ==, 1);
  g_assert_cmpuint (cleanup_starts, ==, 1);
  g_assert_cmpuint (target_closes, ==, 0);
  enroll_stop_cb (device, NULL, &self);
  g_assert_cmpuint (target_closes, ==, 1);
  g_assert_cmpuint (updates, ==, 2);

  /* A modal with no scan still releases the reader on lock. */
  self.dialog_state = DIALOG_STATE_DEVICE_CLAIMED;
  session_active_changed (&self, TRUE);
  g_assert_true (self.session_locked);
  g_assert_true (self.release_on_lock);
  g_assert_cmpuint (release_calls, ==, 1);
  g_assert_cmpuint (claim_calls, ==, 0);

  /* Lock during enrollment must drain EnrollStop before Release. */
  self.dialog_state = DIALOG_STATE_DEVICE_CLAIMED | DIALOG_STATE_DEVICE_ENROLLING;
  self.enroll_submitted = TRUE;
  session_active_changed (&self, TRUE);
  g_assert_cmpuint (stop_calls, ==, 2);
  g_assert_cmpuint (release_calls, ==, 1);
  enroll_stop_cb (device, NULL, &self);
  g_assert_cmpuint (release_calls, ==, 2);
  g_assert_cmpuint (updates, ==, 3);

  /* Unlock never bypasses cleanup; Claim itself checks pending state. */
  session_active_changed (&self, FALSE);
  g_assert_false (self.session_locked);
  g_assert_cmpuint (claim_calls, ==, 1);

  /* Closing the dialog must make a late reply inert. */
  self.device = NULL;
  visible = NULL;
  enroll_stop_cb (device, NULL, &self);
  g_assert_null (visible);
  g_assert_cmpuint (updates, ==, 3);
  /* fprintd adds a duplicate-check stage before the driver's 34 stages.
   * Confirm at the last two stages in both forms, never a training stage.
   */
  for (guint total = 34; total <= 35; total++)
    {
      self.device = device;
      self.target = &self;
      self.dialog_state = DIALOG_STATE_DEVICE_ENROLLING;
      self.enroll_stages_passed = 0;
      reported_stages = total;
      for (guint stage = 1; stage < total; stage++)
        {
          handle_enroll_signal (&self, "enroll-stage-passed", FALSE);
          g_assert_cmpuint (self.enroll_stages_passed, ==, stage);
          g_assert_cmpint (feedback_state, ==, ENROLL_STATE_SUCCESS);
          g_assert_nonnull (feedback);
          g_assert_cmpint (strstr (feedback, "confirm") != NULL, ==, stage >= total - 2);
          g_assert_cmpfloat (self.enroll_progress, <, 1.0);
        }
      handle_enroll_signal (&self, "enroll-completed", TRUE);
      g_assert_cmpfloat (self.enroll_progress, ==, 1.0);
      g_assert_cmpint (feedback_state, ==, ENROLL_STATE_COMPLETED);
    }
  /* An ordinary reader keeps the upstream success indication. */
  self.target = NULL;
  self.enroll_stages_passed = 0;
  reported_stages = 8;
  handle_enroll_signal (&self, "enroll-stage-passed", FALSE);
  g_assert_null (feedback);
  g_clear_handle_id (&self.enroll_stage_passed_id, g_source_remove);
  g_free (feedback);
  g_object_unref (self.cancellable);
  g_autoptr(GObject) target = g_object_new (G_TYPE_OBJECT, NULL);
  self.target = target;
  self.dialog_state = DIALOG_STATE_DEVICE_ENROLLING | DIALOG_STATE_DEVICE_ENROLL_STARTING;
  self.pending_finger = g_strdup ("right-index-finger");
  self.enroll_submitted = FALSE;
  target_prepared (device, NULL, &self);
  g_assert_cmpuint (start_calls, ==, 0);
  target_prepared (target, NULL, &self);
  g_assert_cmpuint (start_calls, ==, 0);
  g_assert_null (self.target);
  g_assert_null (self.pending_finger);
  g_assert_false (self.enroll_submitted);

  self.target = target;
  self.dialog_state = DIALOG_STATE_DEVICE_ENROLLING | DIALOG_STATE_DEVICE_ENROLL_STARTING;
  self.pending_finger = g_strdup ("right-index-finger");
  target_ready = TRUE;
  target_prepared (target, NULL, &self);
  g_assert_cmpuint (start_calls, ==, 1);
  g_assert_true (self.enroll_submitted);
  g_assert_null (self.pending_finger);
  g_object_unref (device);
  g_print ("PASS: enrollment cancellation is idempotent and preserves real errors\n");
  return 0;
}
'''

Path("dialog-test.c").write_text(
    support + function("update_enroll_progress") + function("handle_enroll_stage_passed") + function("handle_enroll_completed")
    + function("handle_enroll_failed") + function("handle_enroll_retry")
    + function("handle_enroll_signal") + function("enroll_stop_cb")
    # Only the stack fixture's reference ownership differs from the real callback.
    + function("enroll_stop").replace("g_object_ref (self)", "self")
    + function("cancel_button_clicked_cb")
    + function("start_enrollment").replace("g_object_ref (self)", "self")
    + function("target_failed") + function("target_prepared")
    + function("session_active_changed") + tests
)
flags = subprocess.check_output(
    ["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True
)
subprocess.run(
    shlex.split(os.environ.get("CC", "cc"))
    + ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-unused-function",
       "dialog-test.c", "-o", "dialog-test"]
    + shlex.split(flags),
    check=True,
)
subprocess.run(["./dialog-test"], check=True)
