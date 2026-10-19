/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "ppd-driver-oneplus8.h"
#include "ppd-utils.h"

#define CPU_ROOT "/sys/devices/system/cpu/cpufreq"
#define GPU_ROOT "/sys/class/devfreq/3d00000.gpu"

struct _PpdDriverOneplus8 {
  PpdDriverPlatform parent_instance;
};

G_DEFINE_TYPE (PpdDriverOneplus8, ppd_driver_oneplus8, PPD_TYPE_DRIVER_PLATFORM)

typedef struct {
  char *path;
  char *before;
  char *after;
} Change;

static void
change_free (gpointer data)
{
  Change *change = data;

  g_free (change->path);
  g_free (change->before);
  g_free (change->after);
  g_free (change);
}

static char *
read_attribute (const char *directory, const char *name, GError **error)
{
  g_autofree char *relative = g_build_filename (directory, name, NULL);
  g_autofree char *path = ppd_utils_get_sysfs_path (relative);
  char *value = NULL;

  if (!g_file_get_contents (path, &value, NULL, error))
    return NULL;
  return g_strstrip (value);
}

static gboolean
add_change (GPtrArray *changes, const char *directory, const char *name,
            const char *value, GError **error)
{
  g_autofree char *before = read_attribute (directory, name, error);
  g_autofree char *relative = g_build_filename (directory, name, NULL);
  Change *change;

  if (!before)
    return FALSE;
  change = g_new0 (Change, 1);
  change->path = ppd_utils_get_sysfs_path (relative);
  change->before = g_steal_pointer (&before);
  change->after = g_strdup (value);
  g_ptr_array_add (changes, change);
  return TRUE;
}

/* Pick an advertised operating point, never an invented clock frequency. */
static char *
frequency_limit (const char *directory, const char *attribute,
                 guint percent, GError **error)
{
  g_autofree char *contents = read_attribute (directory, attribute, error);
  g_auto (GStrv) words = NULL;
  guint64 maximum = 0, minimum = G_MAXUINT64, selected = 0;

  if (!contents)
    return NULL;
  words = g_strsplit_set (contents, " \t\n", -1);
  for (guint i = 0; words[i]; i++) {
    guint64 value;

    if (!*words[i])
      continue;
    if (!g_ascii_string_to_unsigned (words[i], 10, 1, G_MAXUINT32, &value, error))
      return NULL;
    maximum = MAX (maximum, value);
    minimum = MIN (minimum, value);
  }
  if (!maximum) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                         "No supported clock frequencies");
    return NULL;
  }
  for (guint i = 0; words[i]; i++) {
    guint64 value;

    if (!*words[i])
      continue;
    value = g_ascii_strtoull (words[i], NULL, 10);
    if (value <= maximum * percent / 100)
      selected = MAX (selected, value);
  }
  return g_strdup_printf ("%" G_GUINT64_FORMAT, selected ? selected : minimum);
}

static gboolean
has_compatible (void)
{
  g_autofree char *path = ppd_utils_get_sysfs_path ("/sys/firmware/devicetree/base/compatible");
  g_autofree char *contents = NULL;
  gsize size;

  if (!g_file_get_contents (path, &contents, &size, NULL))
    return FALSE;
  for (gsize offset = 0; offset < size; offset += strlen (contents + offset) + 1) {
    if (g_str_equal (contents + offset, "oneplus,instantnoodle"))
      return TRUE;
  }
  return FALSE;
}

static PpdProbeResult
ppd_driver_oneplus8_probe (PpdDriver *driver)
{
  const guint policies[] = { 0, 4, 7 };
  g_autofree char *gpu = NULL;

  if (!has_compatible ())
    return PPD_PROBE_RESULT_FAIL;
  for (guint i = 0; i < G_N_ELEMENTS (policies); i++) {
    g_autofree char *directory = g_strdup_printf (CPU_ROOT "/policy%u", policies[i]);
    g_autofree char *name = read_attribute (directory, "scaling_driver", NULL);
    g_autofree char *governors = read_attribute (directory, "scaling_available_governors", NULL);

    if (g_strcmp0 (name, "qcom-cpufreq-hw") != 0 || !governors ||
        !strstr (governors, "schedutil") || !strstr (governors, "performance"))
      return PPD_PROBE_RESULT_FAIL;
  }
  gpu = read_attribute (GPU_ROOT, "available_governors", NULL);
  if (!gpu || !strstr (gpu, "simple_ondemand"))
    return PPD_PROBE_RESULT_FAIL;
  return PPD_PROBE_RESULT_SUCCESS;
}

static gboolean
check_minimum (const char *directory, const char *attribute, const char *limit, GError **error)
{
  g_autofree char *contents = read_attribute (directory, attribute, error);
  guint64 minimum;

  if (!contents || !g_ascii_string_to_unsigned (contents, 10, 0, G_MAXUINT32, &minimum, error))
    return FALSE;
  if (minimum > g_ascii_strtoull (limit, NULL, 10)) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_BUSY,
                         "Another frequency floor prevents this power profile");
    return FALSE;
  }
  return TRUE;
}

static gboolean
ppd_driver_oneplus8_activate_profile (PpdDriver *driver, PpdProfile profile,
                                     PpdProfileActivationReason reason, GError **error)
{
  const guint policies[] = { 0, 4, 7 };
  g_autoptr (GPtrArray) changes = g_ptr_array_new_with_free_func (change_free);
  g_autofree char *gpu_limit = NULL;
  guint cpu_percent, gpu_percent;
  const char *governor;

  if (profile != PPD_PROFILE_POWER_SAVER && profile != PPD_PROFILE_BALANCED &&
      profile != PPD_PROFILE_PERFORMANCE) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Invalid power profile");
    return FALSE;
  }
  cpu_percent = profile == PPD_PROFILE_POWER_SAVER ? @cpuSaverPercent@ : 100;
  gpu_percent = profile == PPD_PROFILE_POWER_SAVER ? @gpuSaverPercent@ : 100;
  governor = profile == PPD_PROFILE_PERFORMANCE ? "performance" : "schedutil";

  /* Read the complete transaction before changing anything. Thermal QoS and
   * minimum-frequency requests remain owned by the kernel and their callers. */
  for (guint i = 0; i < G_N_ELEMENTS (policies); i++) {
    g_autofree char *directory = g_strdup_printf (CPU_ROOT "/policy%u", policies[i]);
    g_autofree char *limit = frequency_limit (directory, "scaling_available_frequencies",
                                            cpu_percent, error);

    if (!limit || !check_minimum (directory, "scaling_min_freq", limit, error) ||
        !add_change (changes, directory, "scaling_max_freq", limit, error) ||
        !add_change (changes, directory, "scaling_governor", governor, error))
      return FALSE;
  }
  gpu_limit = frequency_limit (GPU_ROOT, "available_frequencies", gpu_percent, error);
  if (!gpu_limit || !check_minimum (GPU_ROOT, "min_freq", gpu_limit, error) ||
      !add_change (changes, GPU_ROOT, "max_freq", gpu_limit, error) ||
      !add_change (changes, GPU_ROOT, "governor", "simple_ondemand", error))
    return FALSE;

  for (guint i = 0; i < changes->len; i++) {
    Change *change = g_ptr_array_index (changes, i);

    if (g_str_equal (change->before, change->after))
      continue;
    if (!ppd_utils_write (change->path, change->after, error)) {
      /* Include the failed write: a short sysfs write may have taken effect. */
      for (gint j = i; j >= 0; j--) {
        Change *previous = g_ptr_array_index (changes, j);
        g_autoptr (GError) rollback_error = NULL;

        if (!ppd_utils_write (previous->path, previous->before, &rollback_error))
          g_prefix_error (error, "Restore failed for %s: %s; ",
                          previous->path, rollback_error->message);
      }
      return FALSE;
    }
  }
  return TRUE;
}

static GObject *
ppd_driver_oneplus8_constructor (GType type, guint n_construct_params,
                                GObjectConstructParam *construct_params)
{
  GObject *object = G_OBJECT_CLASS (ppd_driver_oneplus8_parent_class)->constructor (
    type, n_construct_params, construct_params);

  g_object_set (object, "driver-name", "oneplus8", "profiles", PPD_PROFILE_ALL, NULL);
  return object;
}

static void
ppd_driver_oneplus8_class_init (PpdDriverOneplus8Class *klass)
{
  PpdDriverClass *driver_class = PPD_DRIVER_CLASS (klass);

  G_OBJECT_CLASS (klass)->constructor = ppd_driver_oneplus8_constructor;
  driver_class->probe = ppd_driver_oneplus8_probe;
  driver_class->activate_profile = ppd_driver_oneplus8_activate_profile;
}

static void
ppd_driver_oneplus8_init (PpdDriverOneplus8 *self)
{
}
