/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Exercise the real driver and GLib lifecycle against a subprocess fixture.
 * This executable never discovers hardware or invokes the real TEE client.
 */
#define G5_CLIENT "/proc/self/exe"
#include <assert.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdarg.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

static int
fixture_stat (const char *path, struct stat *info)
{
  int result = stat (path, info);

  /* Nix's build user namespace remaps the store's root ownership. The
   * immutable fixture stands in for the root-owned production configuration.
   */
  if (!result && (strcmp (path, G5_USERS) == 0 || strcmp (path, G5_TOUCH_CONFIG) == 0))
    info->st_uid = 0;
  return result;
}

static int touch_pipe[2], touch_fd = -1;

static int
fixture_open (const char *path, int flags, ...)
{
  assert (strcmp (path, "/dev/input/fingerprint-fixture") == 0);
  assert (flags == (O_RDONLY | O_NONBLOCK | O_CLOEXEC));
  touch_fd = dup (touch_pipe[0]);
  return touch_fd;
}

static int
fixture_fstat (int fd, struct stat *info)
{
  int result = fstat (fd, info);

  if (!result && fd == touch_fd)
    info->st_mode = S_IFCHR | 0600;
  return result;
}

static int
fixture_ioctl (int fd, unsigned long request, ...)
{
  va_list args;
  void *pointer;

  assert (fd == touch_fd);
  va_start (args, request);
  pointer = va_arg (args, void *);
  va_end (args);
  if (_IOC_NR (request) == 0x06)
    {
      assert (_IOC_SIZE (request) >= sizeof ("Fingerprint fixture"));
      strcpy (pointer, "Fingerprint fixture");
      return sizeof ("Fingerprint fixture");
    }
  if (_IOC_NR (request) == 0x0a)
    {
      int *values = pointer;
      int code = values[0];

      for (unsigned i = 1; i < _IOC_SIZE (request) / sizeof (int); i++)
        values[i] = code == ABS_MT_TRACKING_ID ? -1 : 0;
      return 0;
    }
  struct input_absinfo *info = pointer;
  memset (info, 0, sizeof (*info));
  if (request == EVIOCGABS (ABS_MT_SLOT))
    info->maximum = 15;
  else if (request == EVIOCGABS (ABS_MT_POSITION_X))
    info->maximum = 1079;
  else if (request == EVIOCGABS (ABS_MT_POSITION_Y))
    info->maximum = 2399;
  else
    assert (0);
  return 0;
}

static char *test_pending_dir;
#define G5_PENDING_DIR test_pending_dir

#define stat(path, info) fixture_stat (path, info)
#define open fixture_open
#define ioctl fixture_ioctl
#define fstat fixture_fstat
#include "goodixtee.c"
#undef stat
#undef open
#undef ioctl
#undef fstat

static gboolean
place_finger (gpointer unused)
{
  static int identity;
  const struct input_event events[] = {
    { .type = EV_ABS, .code = ABS_MT_SLOT, .value = 0 },
    { .type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = -1 },
    { .type = EV_SYN, .code = SYN_REPORT },
    { .type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = ++identity },
    { .type = EV_ABS, .code = ABS_MT_POSITION_X, .value = 540 },
    { .type = EV_ABS, .code = ABS_MT_POSITION_Y, .value = 1910 },
    { .type = EV_SYN, .code = SYN_REPORT },
  };

  (void) unused;
  g_assert_cmpint (write (touch_pipe[1], events, sizeof (events)), ==, sizeof (events));
  return G_SOURCE_REMOVE;
}

static volatile sig_atomic_t fixture_cancelled;

static void
fixture_signal (int signum)
{
  (void) signum;
  fixture_cancelled = 1;
}

static int
fixture_main (const gchar *operation)
{
  const gchar *scenario = g_getenv ("GOODIXTEE_TEST_SCENARIO");

  setvbuf (stdout, NULL, _IOLBF, 0);
  if (g_str_equal (scenario, "cancel"))
    {
      signal (SIGTERM, fixture_signal);
      puts ("fixture_ready=1");
      while (!fixture_cancelled)
        g_usleep (1000);
      /* Completion must wait for cleanup, rather than just cancelling reads. */
      g_usleep (50000);
      puts ("fingerprint_result=cancelled cleanup=0");
      return 1;
    }
  if (g_str_equal (operation, "delete-template"))
    {
      if (g_str_equal (scenario, "delete-failure") || g_str_equal (scenario, "enroll-delete-failure"))
        return 1;
      if (!g_str_equal (scenario, "delete-missing"))
        {
          puts (g_str_equal (scenario, "delete-wrong") ? "fingerprint_deleted=1 finger_id=999 already_absent=0" : g_str_equal (scenario, "delete-absent") ? "fingerprint_deleted=1 finger_id=123 already_absent=1"
                                                                                                                                                          : "fingerprint_deleted=1 finger_id=123 already_absent=0");
        }
      if (g_str_equal (scenario, "delete-duplicate"))
        puts ("fingerprint_deleted=1 finger_id=123 already_absent=0");
      return g_str_equal (scenario, "delete-bad-exit") ? 1 : 0;
    }
  if (g_str_equal (operation, "enrollment-session"))
    {
      gchar line[32];
      if (g_str_equal (scenario, "enroll-full"))
        {
          puts ("enrollment_storage_full=1");
          puts ("completed=8 algorithm_flags=1 cleanup=0 result=1007");
          return 1;
        }
      puts ("enrollment_ready=1 commands=sample,save,cancel timeout_seconds=600");
      g_assert_nonnull (fgets (line, sizeof line, stdin));
      g_assert_cmpstr (line, ==, "sample\n");
      if (g_str_equal (scenario, "enroll-failure"))
        {
          puts ("enrollment_samples=0 template_saved=0 finish=0 result=-121");
          puts ("completed=12 algorithm_flags=1 cleanup=0 result=-121");
          return 1;
        }
      if (g_str_equal (scenario, "enroll-two-contacts"))
        {
          puts ("enrollment_sample=1 remaining=1 part_status_1=0 part_status_2=0");
          g_assert_nonnull (fgets (line, sizeof line, stdin));
          g_assert_cmpstr (line, ==, "sample\n");
        }
      puts ("enrollment_candidate=1 finger_id=123");
      puts ("enrollment_sample=1 remaining=0 part_status_1=0 part_status_2=0");
      g_assert_nonnull (fgets (line, sizeof line, stdin));
      g_assert_cmpstr (line, ==, "save\n");
      puts ("enrollment_samples=1 template_saved=1 finish=0 result=0");
      puts ("enrollment_sample_accepted=1 finger_id=123 remaining=0 part_status_1=0 part_status_2=0");
      return 0;
    }
  if (g_str_equal (scenario, "no-match") || g_str_equal (scenario, "enroll-unmatchable") ||
      g_str_equal (scenario, "enroll-delete-failure"))
    {
      puts ("fingerprint_result=no-match cleanup=0");
      return 1;
    }
  if (g_str_equal (scenario, "retry"))
    {
      puts ("fingerprint_result=retry-quality cleanup=0");
      return 1;
    }
  if (g_str_equal (scenario, "match-failure"))
    {
      puts ("fingerprint_result=error cleanup=0");
      return 1;
    }
  if (g_str_equal (scenario, "enroll-wrong-finger"))
    {
      puts ("fingerprint_matched=1 finger_id=999 token_fields_valid=1 token_hmac_present=1 token_hmac_verified=1");
      puts ("fingerprint_result=match cleanup=0");
      return 0;
    }
  if (!g_str_equal (scenario, "missing-identity"))
    printf ("fingerprint_matched=1 finger_id=123 token_fields_valid=1 "
            "token_hmac_present=1 token_hmac_verified=%u\n",
            !g_str_equal (scenario, "unverified-token"));
  puts (g_str_equal (scenario, "bad-cleanup") ? "fingerprint_result=match cleanup=-1" : "fingerprint_result=match cleanup=0");
  return g_str_equal (scenario, "bad-exit") ? 1 : 0;
}

typedef struct
{
  FpiDeviceGoodixtee *device;
  GCancellable *cancellable;
} CancelData;

static gboolean
cancel_when_ready (gpointer data)
{
  CancelData *cancel = data;

  if (!cancel->device->output_bytes)
    return G_SOURCE_CONTINUE;
  g_cancellable_cancel (cancel->cancellable);
  return G_SOURCE_REMOVE;
}

static gboolean
cancel_without_touch (gpointer data)
{
  CancelData *cancel = data;

  g_assert_null (cancel->device->child);
  g_assert_true (cancel->device->touch.armed);
  g_cancellable_cancel (cancel->cancellable);
  return G_SOURCE_REMOVE;
}

static gboolean
reposition_after_progress (gpointer data)
{
  FpiDeviceGoodixtee *device = data;
  static gint64 first_progress;

  if (!device->stage)
    return G_SOURCE_CONTINUE;
  if (!first_progress)
    first_progress = g_get_monotonic_time ();
  g_assert_cmpuint (device->stage, ==, 31);
  g_assert_true (device->touch.armed);
  g_assert_nonnull (device->child);
  if (g_get_monotonic_time () - first_progress < 300000)
    return G_SOURCE_CONTINUE;
  place_finger (NULL);
  return G_SOURCE_REMOVE;
}

static void
check_verify (const gchar *scenario, guint finger, gint expected)
{
  g_autoptr (FpDevice) device = g_object_new (fpi_device_goodixtee_get_type (), NULL);
  g_autoptr (FpPrint) print = g_object_ref_sink (fp_print_new (device));
  g_autoptr (GError) error = NULL;
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  CancelData cancel = { FPI_DEVICE_GOODIXTEE (device), cancellable };
  gboolean match = FALSE, ok;

  fp_print_set_username (print, "test");
  fpi_print_set_type (print, FPI_PRINT_RAW);
  g_object_set (print, "fpi-data", g_variant_new ("(uu)", 2002000, finger), NULL);
  g_assert_true (fp_device_open_sync (device, NULL, &error));
  g_assert_no_error (error);
  g_setenv ("GOODIXTEE_TEST_SCENARIO", scenario, TRUE);
  if (g_str_equal (scenario, "cancel"))
    g_timeout_add (1, cancel_when_ready, &cancel);
  if (g_str_equal (scenario, "no-touch"))
    g_timeout_add (200, cancel_without_touch, &cancel);
  else
    g_timeout_add (10, place_finger, NULL);
  ok = fp_device_verify_sync (device, print, cancellable, NULL, NULL, &match, NULL, &error);
  if (expected >= 0)
    {
      g_assert_true (ok);
      g_assert_no_error (error);
      g_assert_cmpint (match, ==, expected);
      /* The same open device must support a second explicit attempt. */
      match = !expected;
      g_timeout_add (10, place_finger, NULL);
      g_assert_true (fp_device_verify_sync (device, print, NULL, NULL, NULL, &match, NULL, &error));
      g_assert_no_error (error);
      g_assert_cmpint (match, ==, expected);
    }
  else
    {
      g_assert_false (ok);
      if (expected == -2)
        g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
      else if (expected == -3)
        g_assert_error (error, FP_DEVICE_RETRY, FP_DEVICE_RETRY_CENTER_FINGER);
      else if (expected == -4)
        g_assert_error (error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL);
      else
        g_assert_error (error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO);
      g_clear_error (&error);
      if (expected == -4)
        {
          g_setenv ("GOODIXTEE_TEST_SCENARIO", "match", TRUE);
          g_timeout_add (10, place_finger, NULL);
          g_assert_true (fp_device_verify_sync (device, print, NULL, NULL, NULL,
                                                &match, NULL, &error));
          g_assert_no_error (error);
          g_assert_true (match);
        }
    }
  g_assert_null (FPI_DEVICE_GOODIXTEE (device)->child);
  g_assert_cmpuint (FPI_DEVICE_GOODIXTEE (device)->touch.settle, ==, 0);
  g_assert_true (fp_device_close_sync (device, NULL, &error));
  g_assert_no_error (error);
}

static void
check_empty_identify (void)
{
  g_autoptr (FpDevice) device = g_object_new (fpi_device_goodixtee_get_type (), NULL);
  g_autoptr (GPtrArray) prints = g_ptr_array_new ();
  g_autoptr (FpPrint) match = NULL;
  g_autoptr (GError) error = NULL;

  g_assert_true (fp_device_open_sync (device, NULL, &error));
  g_assert_no_error (error);
  g_assert_true (fp_device_identify_sync (device, prints, NULL, NULL, NULL,
                                          &match, NULL, &error));
  g_assert_no_error (error);
  g_assert_null (match);
  g_assert_null (FPI_DEVICE_GOODIXTEE (device)->child);
  g_assert_cmpuint (FPI_DEVICE_GOODIXTEE (device)->output_bytes, ==, 0);
  g_assert_true (fp_device_close_sync (device, NULL, &error));
  g_assert_no_error (error);
}

static void
check_identify (gboolean include_match)
{
  g_autoptr (FpDevice) device = g_object_new (fpi_device_goodixtee_get_type (), NULL);
  g_autoptr (GPtrArray) prints = g_ptr_array_new_with_free_func (g_object_unref);
  g_autoptr (FpPrint) match = NULL;
  g_autoptr (GError) error = NULL;

  for (guint i = 0; i < (include_match ? 2 : 1); i++)
    {
      FpPrint *print = g_object_ref_sink (fp_print_new (device));
      fp_print_set_username (print, "test");
      fpi_print_set_type (print, FPI_PRINT_RAW);
      g_object_set (print, "fpi-data", g_variant_new ("(uu)", 2002000, i ? 123 : 999), NULL);
      g_ptr_array_add (prints, print);
    }
  g_setenv ("GOODIXTEE_TEST_SCENARIO", "match", TRUE);
  g_assert_true (fp_device_open_sync (device, NULL, &error));
  g_assert_no_error (error);
  g_timeout_add (10, place_finger, NULL);
  g_assert_true (fp_device_identify_sync (device, prints, NULL, NULL, NULL,
                                          &match, NULL, &error));
  g_assert_no_error (error);
  if (include_match)
    g_assert_true (match == g_ptr_array_index (prints, 1));
  else
    g_assert_null (match);
  g_assert_null (FPI_DEVICE_GOODIXTEE (device)->child);
  g_assert_true (fp_device_close_sync (device, NULL, &error));
  g_assert_no_error (error);
}

typedef struct
{
  guint count;
  guint last;
} EnrollmentProgress;

static void
check_enrollment_progress (FpDevice *device, gint completed_stages, FpPrint *print, gpointer data, GError *error)
{
  EnrollmentProgress *progress = data;

  (void) device;
  (void) print;
  if (error)
    return;
  /* fprintd forwards one notification per callback, without its stage number. */
  progress->count++;
  g_assert_cmpuint (completed_stages, ==, progress->last + 1);
  progress->last = completed_stages;
}

static gboolean
place_repeatedly (gpointer unused)
{
  place_finger (unused);
  return G_SOURCE_CONTINUE;
}

static void
check_enroll (void)
{
  g_autoptr (FpDevice) device = g_object_new (fpi_device_goodixtee_get_type (), NULL);
  g_autoptr (FpPrint) print = g_object_ref_sink (fp_print_new (device)), enrolled = NULL;
  g_autoptr (GError) error = NULL;
  guint group, finger;
  EnrollmentProgress progress = { 0 };

  fp_print_set_username (print, "test");
  g_setenv ("GOODIXTEE_TEST_SCENARIO", "enroll-failure", TRUE);
  g_assert_true (fp_device_open_sync (device, NULL, &error));
  g_timeout_add (10, place_finger, NULL);
  enrolled = fp_device_enroll_sync (device, print, NULL, NULL, NULL, &error);
  g_assert_null (enrolled);
  g_assert_error (error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL);
  g_clear_error (&error);
  g_assert_null (FPI_DEVICE_GOODIXTEE (device)->child);
  g_assert_cmpuint (FPI_DEVICE_GOODIXTEE (device)->touch.settle, ==, 0);
  /* Capacity rejection arrives before capture; keep the reader usable. */
  g_setenv ("GOODIXTEE_TEST_SCENARIO", "enroll-full", TRUE);
  enrolled = fp_device_enroll_sync (device, print, NULL, NULL, NULL, &error);
  g_assert_null (enrolled);
  g_assert_error (error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_FULL);
  g_clear_error (&error);
  g_assert_null (FPI_DEVICE_GOODIXTEE (device)->child);
  g_assert_cmpuint (FPI_DEVICE_GOODIXTEE (device)->touch.settle, ==, 0);

  /* fprintd keeps the device claim on a normal enrollment failure. Reuse it. */
  g_setenv ("GOODIXTEE_TEST_SCENARIO", "enroll-two-contacts", TRUE);
  g_timeout_add (10, reposition_after_progress, FPI_DEVICE_GOODIXTEE (device));
  g_timeout_add (10, place_finger, NULL);
  guint contact = g_timeout_add (700, place_repeatedly, NULL);
  enrolled = fp_device_enroll_sync (device, print, NULL, check_enrollment_progress, &progress, &error);
  g_source_remove (contact);
  g_assert_no_error (error);
  g_assert_nonnull (enrolled);
  g_assert_cmpuint (progress.count, ==, G5_STAGES - 1);
  g_assert_cmpuint (progress.last, ==, G5_STAGES - 1);
  g_assert_true (print_identity (enrolled, &group, &finger));
  g_assert_cmpuint (group, ==, 2002000);
  g_assert_cmpuint (finger, ==, 123);
  g_assert_true (fp_print_get_device_stored (enrolled));
  g_assert_null (FPI_DEVICE_GOODIXTEE (device)->child);
  g_assert_true (fp_device_close_sync (device, NULL, &error));
  g_assert_no_error (error);
}

static void
check_unmatchable_enrollment (const gchar *scenario)
{
  g_autoptr (FpDevice) device = g_object_new (fpi_device_goodixtee_get_type (), NULL);
  g_autoptr (FpPrint) print = g_object_ref_sink (fp_print_new (device)), enrolled = NULL;
  g_autoptr (GError) error = NULL;

  fp_print_set_username (print, "test");
  g_setenv ("GOODIXTEE_TEST_SCENARIO", scenario, TRUE);
  g_assert_true (fp_device_open_sync (device, NULL, &error));
  g_assert_no_error (error);
  guint contact = g_timeout_add (200, place_repeatedly, NULL);
  enrolled = fp_device_enroll_sync (device, print, NULL, NULL, NULL, &error);
  g_source_remove (contact);
  /* Saving a template that cannot recognize this finger is not success. */
  g_assert_null (enrolled);
  g_assert_error (error, FP_DEVICE_ERROR, (g_str_equal (scenario, "bad-cleanup") ? FP_DEVICE_ERROR_PROTO : FP_DEVICE_ERROR_GENERAL));
  g_clear_error (&error);
  guint pending = 0;
  g_assert_true (pending_read (2002000, &pending, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (pending, ==, g_str_equal (scenario, "enroll-delete-failure") ? 123 : 0);
  if (pending)
    {
      /* The next enrollment removes only the persisted unverified identity. */
      g_setenv ("GOODIXTEE_TEST_SCENARIO", "enroll-unmatchable", TRUE);
      contact = g_timeout_add (200, place_repeatedly, NULL);
      enrolled = fp_device_enroll_sync (device, print, NULL, NULL, NULL, &error);
      g_source_remove (contact);
      g_assert_null (enrolled);
      g_assert_error (error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL);
      g_clear_error (&error);
      g_assert_true (pending_read (2002000, &pending, &error));
      g_assert_cmpuint (pending, ==, 0);
    }
  g_assert_true (fp_device_close_sync (device, NULL, &error));
  g_assert_no_error (error);
}

/* A held training contact must never confirm itself. Cancellation after one
 * fresh match must still remove the provisional template before replying.
 */
typedef struct
{
  CancelData cancel;
  guint step;
  gint64 since;
} ConfirmationCancel;

static gboolean
cancel_confirmation (gpointer data)
{
  ConfirmationCancel *test = data;
  FpiDeviceGoodixtee *device = test->cancel.device;

  if (device->enroll_phase != ENROLL_CONFIRM || device->child)
    return G_SOURCE_CONTINUE;
  if (!test->since)
    test->since = g_get_monotonic_time ();
  if (g_get_monotonic_time () - test->since < 300000)
    return G_SOURCE_CONTINUE;
  g_assert_true (device->touch.armed);
  g_assert_cmpuint (device->confirmations, ==, test->step);
  g_assert_cmpuint (device->confirmation_attempts, ==, test->step);
  if (!test->step)
    {
      test->step++;
      test->since = 0;
      place_finger (NULL);
      return G_SOURCE_CONTINUE;
    }
  g_cancellable_cancel (test->cancel.cancellable);
  return G_SOURCE_REMOVE;
}

static void
check_cancel_confirmation (void)
{
  g_autoptr (FpDevice) device = g_object_new (fpi_device_goodixtee_get_type (), NULL);
  g_autoptr (FpPrint) print = g_object_ref_sink (fp_print_new (device)), enrolled = NULL;
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  g_autoptr (GError) error = NULL;
  ConfirmationCancel test = { .cancel = { FPI_DEVICE_GOODIXTEE (device), cancellable } };
  guint pending = 0;

  fp_print_set_username (print, "test");
  g_setenv ("GOODIXTEE_TEST_SCENARIO", "match", TRUE);
  g_assert_true (fp_device_open_sync (device, NULL, &error));
  g_timeout_add (10, place_finger, NULL);
  g_timeout_add (10, cancel_confirmation, &test);
  enrolled = fp_device_enroll_sync (device, print, cancellable, NULL, NULL, &error);
  g_assert_null (enrolled);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);
  g_assert_null (test.cancel.device->child);
  g_assert_cmpuint (test.cancel.device->confirmation_timeout, ==, 0);
  g_assert_true (pending_read (2002000, &pending, &error));
  g_assert_cmpuint (pending, ==, 0);
  g_assert_true (fp_device_close_sync (device, NULL, &error));
  g_assert_no_error (error);
}

static void
check_pending_state (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *path = g_build_filename (G5_PENDING_DIR, "2002000", NULL);
  guint finger = 0;

  g_assert_true (pending_write (2002000, 123, &error));
  g_assert_false (pending_write (2002000, 999, &error));
  g_clear_error (&error);
  g_assert_true (pending_read (2002000, &finger, &error));
  g_assert_cmpuint (finger, ==, 123);
  g_assert_false (pending_clear (2002000, 999, &error));
  g_clear_error (&error);
  g_assert_true (pending_clear (2002000, 123, &error));
  g_assert_cmpint (symlink ("nonexistent", path), ==, 0);
  g_assert_false (pending_read (2002000, &finger, &error));
  g_clear_error (&error);
  g_assert_cmpint (g_unlink (path), ==, 0);
  g_assert_true (g_file_set_contents (path, "2002001 123\n", -1, &error));
  g_assert_cmpint (chmod (path, 0600), ==, 0);
  g_assert_false (pending_read (2002000, &finger, &error));
  g_clear_error (&error);
  g_assert_true (g_file_set_contents (path, "2002000 123\n", -1, &error));
  g_assert_cmpint (chmod (path, 0644), ==, 0);
  g_assert_false (pending_read (2002000, &finger, &error));
  g_clear_error (&error);
  g_assert_cmpint (g_unlink (path), ==, 0);
  const char *invalid[] = {
    "2002000 12",
    "2002000 123", /* Partial writes must not become another identity. */
    "2002000 123\nextra",
    "2002000 4294967419\n",
    "4296967296 123\n",
    "2002000 -1\n",
    "2002000 +123\n",
    "2002000 0123\n",
    "2002000 0\n",
    "2002000 123\n\n",
    "2002000 123 \n",
  };
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_assert_true (g_file_set_contents (path, invalid[i], -1, &error));
      g_assert_cmpint (chmod (path, 0600), ==, 0);
      g_assert_false (pending_read (2002000, &finger, &error));
      g_assert_cmpuint (finger, ==, 0);
      g_clear_error (&error);
    }
  const char embedded_nul[] = "2002000 123\0\n";
  g_assert_true (g_file_set_contents (path, embedded_nul, sizeof (embedded_nul) - 1, &error));
  g_assert_cmpint (chmod (path, 0600), ==, 0);
  g_assert_false (pending_read (2002000, &finger, &error));
  g_clear_error (&error);
  g_assert_cmpint (g_unlink (path), ==, 0);
}

static void
check_delete (const gchar *scenario, guint group, guint finger, gint expected)
{
  g_autoptr (FpDevice) device = g_object_new (fpi_device_goodixtee_get_type (), NULL);
  g_autoptr (FpPrint) print = g_object_ref_sink (fp_print_new (device));
  g_autoptr (GError) error = NULL;
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  CancelData cancel = { FPI_DEVICE_GOODIXTEE (device), cancellable };
  gboolean ok;

  fp_print_set_username (print, "test");
  fpi_print_set_type (print, FPI_PRINT_RAW);
  fpi_print_set_device_stored (print, TRUE);
  g_object_set (print, "fpi-data", g_variant_new ("(uu)", group, finger), NULL);
  g_assert_true (fp_device_open_sync (device, NULL, &error));
  g_assert_no_error (error);
  g_assert_true (fp_device_has_feature (device, FP_DEVICE_FEATURE_STORAGE_DELETE));
  g_assert_true (fp_device_has_feature (device, FP_DEVICE_FEATURE_STORAGE));
  g_setenv ("GOODIXTEE_TEST_SCENARIO", scenario, TRUE);
  if (g_str_equal (scenario, "cancel"))
    g_timeout_add (1, cancel_when_ready, &cancel);
  ok = fp_device_delete_print_sync (device, print, cancellable, &error);
  if (!expected)
    {
      g_assert_true (ok);
      g_assert_no_error (error);
    }
  else
    {
      g_assert_false (ok);
      if (expected == 1)
        g_assert_error (error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_GENERAL);
      else if (expected == 2)
        g_assert_error (error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_PROTO);
      else if (expected == 3)
        g_assert_error (error, FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_INVALID);
      else
        g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
      g_clear_error (&error);
    }
  g_assert_null (FPI_DEVICE_GOODIXTEE (device)->child);
  g_assert_cmpuint (FPI_DEVICE_GOODIXTEE (device)->touch.settle, ==, 0);
  if (expected == 3)
    g_assert_cmpuint (FPI_DEVICE_GOODIXTEE (device)->output_bytes, ==, 0);
  /* Failure and cancellation leave the same claim usable for another request. */
  g_cancellable_reset (cancellable);
  g_object_set (print, "fpi-data", g_variant_new ("(uu)", 2002000, 123), NULL);
  g_setenv ("GOODIXTEE_TEST_SCENARIO", "delete-absent", TRUE);
  g_assert_true (fp_device_delete_print_sync (device, print, NULL, &error));
  g_assert_no_error (error);
  g_assert_true (fp_device_close_sync (device, NULL, &error));
  g_assert_no_error (error);
}

int
main (int argc, char **argv)
{
  if (argc > 1 && (g_str_equal (argv[1], "match-sample") ||
                   g_str_equal (argv[1], "enrollment-session") ||
                   g_str_equal (argv[1], "delete-template")))
    {
      if (g_str_equal (argv[1], "delete-template"))
        {
          g_assert_cmpint (argc, ==, 4);
          g_assert_cmpstr (argv[2], ==, "2002000");
          g_assert_cmpstr (argv[3], ==, "123");
        }
      return fixture_main (argv[1]);
    }
  g_test_init (&argc, &argv, NULL);
  test_pending_dir = g_dir_make_tmp ("goodixtee-pending-XXXXXX", NULL);
  g_assert_nonnull (test_pending_dir);
  g_assert_cmpint (pipe (touch_pipe), ==, 0);
  g_assert_cmpint (fcntl (touch_pipe[0], F_SETFL, O_NONBLOCK), ==, 0);
  check_delete ("delete", 2002000, 123, 0);
  check_delete ("delete-absent", 2002000, 123, 0);
  check_delete ("delete-failure", 2002000, 123, 1);
  check_delete ("delete-bad-exit", 2002000, 123, 1);
  check_delete ("delete-missing", 2002000, 123, 2);
  check_delete ("delete-wrong", 2002000, 123, 2);
  check_delete ("delete-duplicate", 2002000, 123, 2);
  check_delete ("delete", 2002001, 123, 3);
  check_delete ("delete", 2002000, 0, 3);
  check_delete ("delete", 2002000, G_MAXUINT, 3);
  check_delete ("cancel", 2002000, 123, 4);
  check_empty_identify ();
  check_identify (TRUE);
  check_identify (FALSE);
  check_verify ("match", 123, 1);
  check_verify ("match", 999, 0);
  check_verify ("no-match", 123, 0);
  check_verify ("retry", 123, -3);
  check_verify ("match-failure", 123, -4);
  check_verify ("missing-identity", 123, -1);
  check_verify ("unverified-token", 123, -1);
  check_verify ("bad-exit", 123, -1);
  check_verify ("bad-cleanup", 123, -1);
  check_verify ("cancel", 123, -2);
  check_verify ("no-touch", 123, -2);
  check_pending_state ();
  check_enroll ();
  check_cancel_confirmation ();
  check_unmatchable_enrollment ("unverified-token");
  check_unmatchable_enrollment ("bad-cleanup");
  check_unmatchable_enrollment ("enroll-unmatchable");
  check_unmatchable_enrollment ("enroll-wrong-finger");
  check_unmatchable_enrollment ("enroll-delete-failure");
  g_assert_cmpint (g_rmdir (test_pending_dir), ==, 0);
  g_free (test_pending_dir);
  close (touch_pipe[0]);
  close (touch_pipe[1]);
  return 0;
}
