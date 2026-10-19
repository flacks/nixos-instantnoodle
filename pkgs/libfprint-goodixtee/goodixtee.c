/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Goodix G5 operations stay in a separate privileged, checked TEE client. */
#define FP_COMPONENT "goodixtee"
#include "drivers_api.h"
#include "goodixtee-pending.h"
#include "goodixtee-protocol.h"
#include "goodixtee-touch.h"
#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>

#ifndef G5_CLIENT
#define G5_CLIENT "@G5_CLIENT@"
#endif
#ifndef G5_USERS
#define G5_USERS "/etc/oneplus8-fingerprint/users.conf"
#endif
#define G5_CAPTURE_STAGES 32
#define G5_STAGES (G5_CAPTURE_STAGES + 2)

typedef enum
{
  ENROLL_NONE,
  ENROLL_TRAIN,
  ENROLL_CONFIRM,
  ENROLL_ROLLBACK,
  ENROLL_RECOVER
} EnrollmentPhase;

struct _FpiDeviceGoodixtee
{
  FpDevice parent;
  GSubprocess *child;
  GDataInputStream *output;
  FpPrint *enroll_print;
  GError *error;
  GoodixTouch touch;
  gboolean ready_seen;
  guint group;
  guint finger;
  guint stage;
  gsize output_bytes;
  gboolean saved;
  gboolean deleted;
  gboolean enrolling;
  gboolean stopped;
  gchar *outcome;
  EnrollmentPhase enroll_phase;
  guint pending_finger, confirmations, confirmation_attempts, confirmation_timeout;
  gboolean journaled;
  GError *enrollment_error;
};
G_DECLARE_FINAL_TYPE (FpiDeviceGoodixtee, fpi_device_goodixtee, FPI, DEVICE_GOODIXTEE, FpDevice)
G_DEFINE_TYPE (FpiDeviceGoodixtee, fpi_device_goodixtee, FP_TYPE_DEVICE)

static void read_line (FpiDeviceGoodixtee *self);
static void start_operation (FpDevice *device,
                             gboolean enrolling);

static gboolean user_configuration (FpPrint *print, guint *group, gchar **secret, gchar **handle, GError **error);
static void start_enrollment_child (FpiDeviceGoodixtee *self, const gchar *operation);
static void rollback_enrollment (FpiDeviceGoodixtee *self, GError *error);

static GError *
protocol_error (const gchar *message)
{
  return fpi_device_error_new_msg (FP_DEVICE_ERROR_PROTO, "%s", message);
}

static void
stop_child (FpiDeviceGoodixtee *self)
{
  goodix_touch_disarm (&self->touch);
  self->stopped = TRUE;
  if (self->child)
    g_subprocess_send_signal (self->child, SIGTERM);
}

static void
fail_child (FpiDeviceGoodixtee *self, GError *error)
{
  if (!self->error)
    self->error = error;
  else
    g_clear_error (&error);
  stop_child (self);
}

static gboolean
write_action (FpiDeviceGoodixtee *self, const gchar *action)
{
  g_autoptr (GError) error = NULL;
  if (!g_output_stream_write_all (g_subprocess_get_stdin_pipe (self->child), action,
                                  strlen (action), NULL, NULL, &error))
    {
      fail_child (self, g_steal_pointer (&error));
      return FALSE;
    }
  return TRUE;
}

static void
touch_ready (gpointer data)
{
  FpiDeviceGoodixtee *self = data;
  FpDevice *device = FP_DEVICE (self);

  fpi_device_report_finger_status (device, FP_FINGER_STATUS_PRESENT);
  if (self->enroll_phase == ENROLL_CONFIRM)
    start_enrollment_child (self, "match-sample");
  else if (self->enrolling && self->child)
    write_action (self, "sample\n");
  else
    start_operation (device, FALSE);
}

static void
touch_error (gpointer data, GError *error)
{
  FpiDeviceGoodixtee *self = data;
  FpDevice *device = FP_DEVICE (self);
  FpiDeviceAction action = fpi_device_get_current_action (device);

  if (self->child)
    fail_child (self, error);
  else if (self->enroll_phase == ENROLL_CONFIRM)
    rollback_enrollment (self, error);
  else if (action == FPI_DEVICE_ACTION_ENROLL || action == FPI_DEVICE_ACTION_VERIFY ||
           action == FPI_DEVICE_ACTION_IDENTIFY)
    fpi_device_action_error (device, error);
  else
    g_error_free (error);
}

static void
request_sample (FpiDeviceGoodixtee *self)
{
  fpi_device_report_finger_status (FP_DEVICE (self), FP_FINGER_STATUS_NEEDED);
  goodix_touch_arm (&self->touch);
}

static gboolean
print_identity (FpPrint *print, guint *group, guint *finger)
{
  g_autoptr (GVariant) data = NULL;
  g_object_get (print, "fpi-data", &data, NULL);
  if (!data || !g_variant_is_of_type (data, G_VARIANT_TYPE ("(uu)")))
    return FALSE;
  g_variant_get (data, "(uu)", group, finger);
  return *group >= 2000000 && *group < 3000000 && *finger && *finger != G_MAXUINT;
}

static gboolean
same_finger (FpiDeviceGoodixtee *self, FpPrint *print)
{
  guint group, finger;

  return print_identity (print, &group, &finger) && group == self->group && finger == self->finger;
}

static void
complete_enrollment (FpiDeviceGoodixtee *self, GError *error)
{
  FpPrint *completed = NULL;

  goodix_touch_disarm (&self->touch);
  g_clear_handle_id (&self->confirmation_timeout, g_source_remove);
  if (!error)
    {
      fpi_print_set_type (self->enroll_print, FPI_PRINT_RAW);
      fpi_print_set_device_stored (self->enroll_print, TRUE);
      g_object_set (self->enroll_print, "fpi-data",
                    g_variant_new ("(uu)", self->group, self->pending_finger), NULL);
      completed = g_object_ref (self->enroll_print);
    }
  self->enroll_phase = ENROLL_NONE;
  self->enrolling = FALSE;
  g_clear_object (&self->enroll_print);
  g_clear_error (&self->enrollment_error);
  g_clear_pointer (&self->outcome, g_free);
  fpi_device_enroll_complete (FP_DEVICE (self), completed, error);
}

static void
start_enrollment_child (FpiDeviceGoodixtee *self, const gchar *operation)
{
  g_autoptr (GError) error = NULL;
  g_autofree gchar *handle = NULL, *group = NULL, *finger = NULL;
  guint configured_group;
  gboolean deleting = g_str_equal (operation, "delete-template");

  if (!user_configuration (self->enroll_print, &configured_group, NULL, &handle, &error) ||
      configured_group != self->group)
    {
      complete_enrollment (self, error ? g_steal_pointer (&error) : protocol_error ("Fingerprint user configuration changed"));
      return;
    }
  group = g_strdup_printf ("%u", self->group);
  finger = g_strdup_printf ("%u", self->pending_finger);
  self->finger = 0;
  self->output_bytes = 0;
  self->stopped = self->deleted = FALSE;
  g_clear_pointer (&self->outcome, g_free);
  self->child = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                  &error, G5_CLIENT, operation, group, deleting ? finger : handle, NULL);
  if (!self->child)
    {
      complete_enrollment (self, g_steal_pointer (&error));
      return;
    }
  self->output = g_data_input_stream_new (g_subprocess_get_stdout_pipe (self->child));
  read_line (self);
}

static void
rollback_enrollment (FpiDeviceGoodixtee *self, GError *error)
{
  goodix_touch_disarm (&self->touch);
  g_clear_handle_id (&self->confirmation_timeout, g_source_remove);
  if (!self->journaled)
    {
      complete_enrollment (self, error);
      return;
    }
  g_clear_error (&self->enrollment_error);
  self->enrollment_error = error;
  self->enroll_phase = ENROLL_ROLLBACK;
  start_enrollment_child (self, "delete-template");
}

static gboolean
confirmation_expired (gpointer data)
{
  FpiDeviceGoodixtee *self = data;
  GError *error = fpi_device_error_new_msg (FP_DEVICE_ERROR_GENERAL,
                                            "Fingerprint confirmation timed out");

  self->confirmation_timeout = 0;
  if (self->child)
    fail_child (self, error);
  else
    rollback_enrollment (self, error);
  return G_SOURCE_REMOVE;
}

static void
enrollment_child_done (FpiDeviceGoodixtee *self, gboolean success, GError *error)
{
  FpDevice *device = FP_DEVICE (self);

  if (self->enroll_phase == ENROLL_ROLLBACK || self->enroll_phase == ENROLL_RECOVER)
    {
      gboolean recovering = self->enroll_phase == ENROLL_RECOVER;
      if (!error && (!success || !self->deleted))
        error = fpi_device_error_new_msg (FP_DEVICE_ERROR_GENERAL,
                                          "Unverified fingerprint cleanup failed; retry enrollment to recover");
      if (!error)
        pending_clear (self->group, self->pending_finger, &error);
      if (error)
        {
          complete_enrollment (self, error);
          return;
        }
      self->journaled = FALSE;
      if (recovering && !fpi_device_action_is_cancelled (device))
        {
          g_clear_object (&self->enroll_print);
          start_operation (device, TRUE);
          return;
        }
      if (recovering)
        error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Fingerprint operation cancelled");
      else
        error = g_steal_pointer (&self->enrollment_error);
      complete_enrollment (self, error);
      return;
    }
  if (self->enroll_phase == ENROLL_TRAIN)
    {
      if (!error && (!success || !self->saved || !self->journaled ||
                     self->finger != self->pending_finger))
        error = fpi_device_error_new_msg (FP_DEVICE_ERROR_GENERAL,
                                          "Enrollment did not save a provisional template cleanly");
      if (error)
        {
          rollback_enrollment (self, error);
          return;
        }
      self->enroll_phase = ENROLL_CONFIRM;
      self->confirmations = self->confirmation_attempts = 0;
      self->confirmation_timeout = g_timeout_add_seconds (60, confirmation_expired, self);
      while (self->stage < G5_CAPTURE_STAGES)
        fpi_device_enroll_progress (device, ++self->stage, NULL, NULL);
      request_sample (self);
      return;
    }
  gboolean matched = success && g_strcmp0 (self->outcome, "match") == 0 && self->finger;
  gboolean rejected = !success && (g_strcmp0 (self->outcome, "no-match") == 0 ||
                                   g_strcmp0 (self->outcome, "retry-quality") == 0);
  if (!error && !matched && !rejected)
    error = fpi_device_error_new_msg (FP_DEVICE_ERROR_GENERAL, "Fingerprint confirmation failed");
  if (error)
    {
      rollback_enrollment (self, error);
      return;
    }
  self->confirmation_attempts++;
  if (matched && self->finger == self->pending_finger)
    self->confirmations++;
  if (self->confirmations == 2)
    {
      if (!pending_clear (self->group, self->pending_finger, &error))
        {
          rollback_enrollment (self, error);
          return;
        }
      self->journaled = FALSE;
      complete_enrollment (self, NULL);
      return;
    }
  if (self->confirmation_attempts >= 5)
    {
      rollback_enrollment (self, fpi_device_error_new_msg (FP_DEVICE_ERROR_GENERAL,
                                                           "The new fingerprint could not be confirmed; try enrolling again"));
      return;
    }
  if (matched && self->finger == self->pending_finger)
    fpi_device_enroll_progress (device, ++self->stage, NULL, NULL);
  else
    fpi_device_enroll_progress (device, self->stage, NULL,
                                fpi_device_retry_new (FP_DEVICE_RETRY_CENTER_FINGER));
  request_sample (self);
}

static void
child_done (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (FpDevice) device = data;
  FpiDeviceGoodixtee *self = FPI_DEVICE_GOODIXTEE (device);
  g_autoptr (GError) error = NULL;
  gboolean waited = g_subprocess_wait_finish (G_SUBPROCESS (source), result, &error);
  gboolean success = waited && g_subprocess_get_successful (self->child);
  FpiDeviceAction action = fpi_device_get_current_action (device);

  goodix_touch_disarm (&self->touch);
  if (self->error)
    {
      g_clear_error (&error);
      error = g_steal_pointer (&self->error);
    }
  if (fpi_device_action_is_cancelled (device) &&
      self->enroll_phase != ENROLL_ROLLBACK && self->enroll_phase != ENROLL_RECOVER)
    {
      g_clear_error (&error);
      error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                   "Fingerprint operation cancelled");
    }
  g_clear_object (&self->output);
  g_clear_object (&self->child);
  fpi_device_report_finger_status (device, FP_FINGER_STATUS_NONE);

  if (action == FPI_DEVICE_ACTION_DELETE)
    {
      if (!error && !success)
        error = fpi_device_error_new_msg (FP_DEVICE_ERROR_GENERAL,
                                          "Template deletion or cleanup failed");
      if (!error && !self->deleted)
        error = protocol_error ("Helper did not confirm deletion of the requested template");
      fpi_device_delete_complete (device, g_steal_pointer (&error));
    }
  else if (self->enrolling)
    {
      enrollment_child_done (self, success, g_steal_pointer (&error));
      return;
    }
  else
    {
      gboolean matched = success && g_strcmp0 (self->outcome, "match") == 0;
      gboolean rejected = !success && g_strcmp0 (self->outcome, "no-match") == 0;
      gboolean retry = !success && g_strcmp0 (self->outcome, "retry-quality") == 0;
      if (!error && !success && (!self->outcome || g_str_equal (self->outcome, "error")))
        error = fpi_device_error_new_msg (FP_DEVICE_ERROR_GENERAL,
                                          "Matching helper could not complete the operation");
      if (!error && matched && (!self->finger || self->finger == G_MAXUINT))
        error = protocol_error ("Matching helper omitted the verified finger identity");
      if (!error && !matched && !rejected && !retry)
        error = protocol_error ("Matching helper failed or returned an incomplete result");
      if (!error)
        {
          GError *scan_error = retry ? fpi_device_retry_new (FP_DEVICE_RETRY_CENTER_FINGER) : NULL;
          if (action == FPI_DEVICE_ACTION_VERIFY)
            {
              FpPrint *print;
              fpi_device_get_verify_data (device, &print);
              fpi_device_verify_report (
                  device, retry ? FPI_MATCH_ERROR : (matched && same_finger (self, print) ? FPI_MATCH_SUCCESS : FPI_MATCH_FAIL),
                  NULL, scan_error);
            }
          else
            {
              GPtrArray *prints;
              FpPrint *match = NULL;
              fpi_device_get_identify_data (device, &prints);
              for (guint i = 0; matched && i < prints->len; i++)
                if (same_finger (self, g_ptr_array_index (prints, i)))
                  match = g_ptr_array_index (prints, i);
              fpi_device_identify_report (device, match, match, scan_error);
            }
        }
      if (action == FPI_DEVICE_ACTION_VERIFY)
        fpi_device_verify_complete (device, g_steal_pointer (&error));
      else
        fpi_device_identify_complete (device, g_steal_pointer (&error));
    }
  g_clear_pointer (&self->outcome, g_free);
}

static void
handle_line (FpiDeviceGoodixtee *self, const gchar *line)
{
  FpDevice *device = FP_DEVICE (self);
  guint sample, remaining, first, second, finger;
  int end = 0;

  if (self->stopped)
    return;
  if (self->enrolling && g_str_equal (line, "enrollment_storage_full=1"))
    {
      /* Preserve the capacity error while the helper drains TEE cleanup. */
      if (!self->error)
        self->error = fpi_device_error_new (FP_DEVICE_ERROR_DATA_FULL);
      return;
    }
  if (fpi_device_get_current_action (device) == FPI_DEVICE_ACTION_DELETE ||
      self->enroll_phase == ENROLL_ROLLBACK || self->enroll_phase == ENROLL_RECOVER)
    {
      if (g_str_has_prefix (line, "fingerprint_deleted="))
        {
          if (self->deleted || !parse_deleted (line, &finger) || finger != (self->enrolling ? self->pending_finger : self->finger))
            fail_child (self, protocol_error ("Invalid template deletion acknowledgment"));
          else
            self->deleted = TRUE;
        }
      return;
    }
  if (self->enroll_phase == ENROLL_TRAIN && parse_candidate (line, &finger))
    {
      if (self->pending_finger)
        fail_child (self, protocol_error ("Duplicate provisional template identity"));
      else
        self->pending_finger = finger;
    }
  else if (self->enroll_phase == ENROLL_TRAIN && g_str_has_prefix (line, "enrollment_ready=1 "))
    {
      if (self->ready_seen)
        {
          fail_child (self, protocol_error ("Duplicate enrollment readiness"));
        }
      else
        {
          self->ready_seen = TRUE;
          request_sample (self);
        }
    }
  else if (self->enroll_phase == ENROLL_TRAIN &&
           sscanf (line, "enrollment_sample=%u remaining=%u part_status_1=%u part_status_2=%u%n",
                   &sample, &remaining, &first, &second, &end) == 4 &&
           !line[end])
    {
      guint stage = MIN (G5_CAPTURE_STAGES - 1, G5_CAPTURE_STAGES - MIN (remaining, G5_CAPTURE_STAGES));
      if (!sample || remaining > G5_CAPTURE_STAGES || stage < self->stage || self->touch.armed)
        {
          fail_child (self, protocol_error ("Invalid enrollment progress"));
          return;
        }
      /* fprintd's EnrollStatus has no stage number: clients count callbacks.
       * A G5 capture can complete several stages, so report each newly completed
       * stage exactly once. The final two stages require independent matches.
       */
      while (self->stage < stage)
        fpi_device_enroll_progress (device, ++self->stage, NULL, NULL);
      if (!remaining)
        {
          g_autoptr (GError) error = NULL;
          if (!self->pending_finger || !pending_write (self->group, self->pending_finger, &error))
            fail_child (self, error ? g_steal_pointer (&error) : protocol_error ("Missing provisional template identity"));
          else
            {
              self->journaled = TRUE;
              write_action (self, "save\n");
            }
        }
      else
        request_sample (self);
    }
  else if (self->enroll_phase == ENROLL_TRAIN && g_str_has_prefix (line, "enrollment_retry="))
    {
      fpi_device_enroll_progress (device, self->stage, NULL,
                                  fpi_device_retry_new (FP_DEVICE_RETRY_REMOVE_FINGER));
      if (!self->touch.armed)
        request_sample (self);
    }
  else if (self->enroll_phase == ENROLL_TRAIN && parse_saved (line))
    {
      self->saved = TRUE;
    }
  else if (self->enroll_phase == ENROLL_TRAIN && parse_enrollment (line, &finger))
    {
      self->finger = finger;
    }
  else if ((!self->enrolling || self->enroll_phase == ENROLL_CONFIRM) && parse_match (line, &finger))
    {
      self->finger = finger;
    }
  else if ((!self->enrolling || self->enroll_phase == ENROLL_CONFIRM) && g_str_has_prefix (line, "fingerprint_result="))
    {
      const gchar *start = line + strlen ("fingerprint_result=");
      const gchar *end_result = strstr (start, " cleanup=0");
      if (self->outcome || !end_result || end_result[strlen (" cleanup=0")])
        fail_child (self, protocol_error ("Invalid matching completion"));
      else
        self->outcome = g_strndup (start, end_result - start);
    }
}

static void
line_ready (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (FpDevice) device = data;
  FpiDeviceGoodixtee *self = FPI_DEVICE_GOODIXTEE (device);
  g_autoptr (GError) error = NULL;
  gsize length;
  g_autofree gchar *line = g_data_input_stream_read_line_finish (G_DATA_INPUT_STREAM (source),
                                                                 result, &length, &error);
  if (line)
    {
      self->output_bytes += length;
      if (length > 1024 || self->output_bytes > 65536)
        fail_child (self, protocol_error ("Fingerprint helper exceeded its output limit"));
      else
        handle_line (self, line);
      read_line (self);
    }
  else
    {
      if (error)
        fail_child (self, g_steal_pointer (&error));
      g_subprocess_wait_async (self->child, NULL, child_done, g_object_ref (device));
    }
}

static void
read_line (FpiDeviceGoodixtee *self)
{
  /* Cancellation must drain the child and its cleanup, not cancel this read. */
  g_data_input_stream_read_line_async (self->output, G_PRIORITY_DEFAULT, NULL, line_ready,
                                       g_object_ref (self));
}

static gboolean
user_configuration (FpPrint *print, guint *group, gchar **secret, gchar **handle, GError **error)
{
  const gchar *username = fp_print_get_username (print);

  g_autoptr (GKeyFile) config = g_key_file_new ();
  struct stat info;
  guint64 number;
  if (!username || stat (G5_USERS, &info) || !S_ISREG (info.st_mode) || info.st_uid != 0 ||
      (info.st_mode & 022))
    {
      *error = protocol_error ("Missing or unsafe fingerprint user configuration");
      return FALSE;
    }
  if (!g_key_file_load_from_file (config, G5_USERS, G_KEY_FILE_NONE, error))
    return FALSE;
  number = g_key_file_get_uint64 (config, username, "Group", error);
  if (*error)
    return FALSE;
  if (number < 2000000 || number >= 3000000)
    {
      *error = protocol_error ("Fingerprint group is outside the Linux allocation");
      return FALSE;
    }
  *group = number;
  *handle = g_key_file_get_string (config, username, "Handle", error);
  if (*error)
    return FALSE;
  if (secret)
    *secret = g_key_file_get_string (config, username, "Secret", error);
  return !*error;
}

static void
start_operation (FpDevice *device, gboolean enrolling)
{
  FpiDeviceGoodixtee *self = FPI_DEVICE_GOODIXTEE (device);

  g_autoptr (GError) error = NULL;
  g_autofree gchar *secret = NULL, *handle = NULL, *group = NULL;
  FpPrint *print = NULL;
  GPtrArray *prints = NULL;
  guint stored_group, stored_finger;

  if (enrolling)
    {
      fpi_device_get_enroll_data (device, &print);
    }
  else if (fpi_device_get_current_action (device) == FPI_DEVICE_ACTION_VERIFY)
    {
      fpi_device_get_verify_data (device, &print);
    }
  else
    {
      fpi_device_get_identify_data (device, &prints);
      if (!prints->len)
        {
          /* fprintd checks for duplicates before the first enrollment too.
           * With no candidates there is no accepted identity to match.
           */
          fpi_device_identify_report (device, NULL, NULL, NULL);
          fpi_device_identify_complete (device, NULL);
          return;
        }
      print = g_ptr_array_index (prints, 0);
    }
  if (!print ||
      !user_configuration (print, &self->group, enrolling ? &secret : NULL, &handle, &error))
    goto fail;
  if (!enrolling)
    {
      for (guint i = 0; i < (prints ? prints->len : 1); i++)
        {
          FpPrint *candidate = prints ? g_ptr_array_index (prints, i) : print;
          if (g_strcmp0 (fp_print_get_username (print), fp_print_get_username (candidate)) ||
              !print_identity (candidate, &stored_group, &stored_finger) ||
              stored_group != self->group)
            goto fail;
        }
    }
  group = g_strdup_printf ("%u", self->group);
  self->enrolling = enrolling;
  self->enroll_phase = enrolling ? ENROLL_TRAIN : ENROLL_NONE;
  self->pending_finger = 0;
  self->journaled = FALSE;
  if (enrolling)
    {
      if (!pending_read (self->group, &self->pending_finger, &error))
        goto fail;
      self->enroll_print = g_object_ref (print);
      if (self->pending_finger)
        {
          self->journaled = TRUE;
          self->enroll_phase = ENROLL_RECOVER;
          start_enrollment_child (self, "delete-template");
          return;
        }
    }
  self->saved = self->stopped = self->ready_seen = FALSE;
  self->finger = self->stage = self->output_bytes = 0;
  self->child = enrolling ? g_subprocess_new (G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                              &error, G5_CLIENT, "enrollment-session", group, secret, handle,
                                              NULL)
                          : g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                              &error, G5_CLIENT, "match-sample", group, handle, NULL);
  if (!self->child)
    goto fail;
  self->output = g_data_input_stream_new (g_subprocess_get_stdout_pipe (self->child));
  read_line (self);
  return;
fail:
  g_clear_object (&self->enroll_print);
  self->enroll_phase = ENROLL_NONE;
  self->enrolling = FALSE;
  fpi_device_action_error (device, error ? g_steal_pointer (&error) : fpi_device_error_new (FP_DEVICE_ERROR_DATA_INVALID));
}

static void
dev_delete (FpDevice *device)
{
  FpiDeviceGoodixtee *self = FPI_DEVICE_GOODIXTEE (device);

  g_autoptr (GError) error = NULL;
  g_autofree gchar *handle = NULL, *group = NULL, *finger = NULL;
  FpPrint *print = NULL;
  guint stored_group;

  goodix_touch_disarm (&self->touch);
  self->enrolling = self->stopped = self->deleted = FALSE;
  self->output_bytes = 0;
  fpi_device_get_delete_data (device, &print);
  if (!print || !user_configuration (print, &self->group, NULL, &handle, &error) ||
      !print_identity (print, &stored_group, &self->finger) || stored_group != self->group)
    {
      fpi_device_delete_complete (device, error ? g_steal_pointer (&error) : fpi_device_error_new (FP_DEVICE_ERROR_DATA_INVALID));
      return;
    }
  group = g_strdup_printf ("%u", self->group);
  finger = g_strdup_printf ("%u", self->finger);
  self->child = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                      G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                  &error, G5_CLIENT, "delete-template", group, finger, NULL);
  if (!self->child)
    {
      fpi_device_delete_complete (device, g_steal_pointer (&error));
      return;
    }
  self->output = g_data_input_stream_new (g_subprocess_get_stdout_pipe (self->child));
  read_line (self);
}

static void
dev_enroll (FpDevice *device)
{
  fpi_device_report_finger_status (device, FP_FINGER_STATUS_NEEDED);
  start_operation (device, TRUE);
}
static void
dev_verify (FpDevice *device)
{
  FpiDeviceGoodixtee *self = FPI_DEVICE_GOODIXTEE (device);

  if (fpi_device_get_current_action (device) == FPI_DEVICE_ACTION_IDENTIFY)
    {
      GPtrArray *prints;

      fpi_device_get_identify_data (device, &prints);
      if (!prints->len)
        {
          fpi_device_identify_report (device, NULL, NULL, NULL);
          fpi_device_identify_complete (device, NULL);
          return;
        }
    }
  self->enrolling = self->stopped = FALSE;
  request_sample (self);
}
static void
dev_cancel (FpDevice *device)
{
  FpiDeviceGoodixtee *self = FPI_DEVICE_GOODIXTEE (device);

  if (self->enroll_phase == ENROLL_ROLLBACK || self->enroll_phase == ENROLL_RECOVER)
    return; /* Complete removal before acknowledging cancellation. */
  stop_child (self);
  if (!self->child && self->enroll_phase == ENROLL_CONFIRM)
    {
      rollback_enrollment (self, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                                      "Fingerprint operation cancelled"));
      return;
    }
  if (!self->child)
    fpi_device_action_error (device, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                                          "Fingerprint operation cancelled"));
}
static void
dev_open (FpDevice *device)
{
  FpiDeviceGoodixtee *self = FPI_DEVICE_GOODIXTEE (device);

  g_autoptr (GError) error = NULL;

  goodix_touch_open (&self->touch, touch_ready, touch_error, self, &error);
  fpi_device_open_complete (device, g_steal_pointer (&error));
}
static void
dev_close (FpDevice *device)
{
  goodix_touch_close (&FPI_DEVICE_GOODIXTEE (device)->touch);
  fpi_device_close_complete (device, NULL);
}

static void
dev_probe (FpDevice *device)
{
  const gchar *node = fpi_device_get_udev_data (device, FPI_DEVICE_UDEV_SUBTYPE_MISC);
  struct stat info;

  if (!node || g_strcmp0 (node, "/dev/oneplus8-fingerprint-power") || stat (node, &info) ||
      !S_ISCHR (info.st_mode))
    fpi_device_probe_complete (device, NULL, NULL,
                               fpi_device_error_new (FP_DEVICE_ERROR_NOT_SUPPORTED));
  else
    fpi_device_probe_complete (device, "oneplus8-g5-tee", "Goodix G5 optical fingerprint", NULL);
}

static void
fpi_device_goodixtee_init (FpiDeviceGoodixtee *self)
{
  self->touch.fd = -1;
}

static void
fpi_device_goodixtee_class_init (FpiDeviceGoodixteeClass *klass)
{
  static const FpIdEntry ids[] = {
    { .udev_types = FPI_DEVICE_UDEV_SUBTYPE_MISC, .misc_name = "oneplus8-fingerprint-power" },
    { .udev_types = 0 },
  };
  FpDeviceClass *device = FP_DEVICE_CLASS (klass);

  device->id = "goodixtee";
  device->full_name = "Goodix G5 trusted application";
  device->type = FP_DEVICE_TYPE_UDEV;
  device->id_table = ids;
  device->scan_type = FP_SCAN_TYPE_PRESS;
  device->nr_enroll_stages = G5_STAGES;
  device->temp_hot_seconds = -1;
  device->probe = dev_probe;
  device->open = dev_open;
  device->close = dev_close;
  device->enroll = dev_enroll;
  device->delete = dev_delete;
  device->verify = dev_verify;
  device->identify = dev_verify;
  device->cancel = dev_cancel;
  fpi_device_class_auto_initialize_features (device);
  /* Templates persist in the trusted app. fprintd uses STORAGE to select its
   * deletion path; the general list/clear APIs are intentionally unsupported.
   */
  device->features |= FP_DEVICE_FEATURE_STORAGE;
}
