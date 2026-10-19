/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cc-fingerprint-target.h"
#include <gtk4-layer-shell.h>
#include <math.h>

#ifndef TARGET_CONFIG
#define TARGET_CONFIG "/etc/gnome-control-center/fingerprint.ini"
#endif

struct _CcFingerprintTarget
{
  GObject parent_instance;
  GWeakRef parent;
  GdkMonitor *monitor;
  GtkWindow *window;
  GtkWidget *area;
  guint glow_tick;
  gint64 glow_start;
  double glow, glow_from, glow_to;
  GtkCssProvider *css;
  GtkApplication *application;
  guint inhibitor;
  GDBusConnection *session;
  guint screen_subscription;
  GTask *task;
  guint ready_timeout;
  guint focus_waits;
  guint expiry;
  gboolean closed;
  gboolean drawn;
  gboolean stopping;
  char *feedback;
  gboolean accepted;
  char *brightness_file;
  int *brightness_levels, *dim_alphas;
  gsize dim_points;
  double surround_alpha;
  int width, height, x, y, radius;
};

G_DEFINE_TYPE (CcFingerprintTarget, cc_fingerprint_target, G_TYPE_OBJECT)
static guint cancelled_signal;

static gboolean
geometry_matches (CcFingerprintTarget *self)
{
  GdkRectangle geometry;
  double scale = gdk_monitor_get_scale (self->monitor);

  gdk_monitor_get_geometry (self->monitor, &geometry);
  /* Logical output sizes are rounded; the GTK buffer scale is an integer
   * ceiling and is not the physical-to-logical coordinate conversion.
   */
  return isfinite (scale) && scale > 0 &&
         fabs (geometry.width * scale - self->width) < scale &&
         fabs (geometry.height * scale - self->height) < scale;
}

static void
cc_fingerprint_target_dispose (GObject *object)
{
  cc_fingerprint_target_close (CC_FINGERPRINT_TARGET (object));
  G_OBJECT_CLASS (cc_fingerprint_target_parent_class)->dispose (object);
}

static void
cc_fingerprint_target_finalize (GObject *object)
{
  CcFingerprintTarget *self = CC_FINGERPRINT_TARGET (object);

  g_weak_ref_clear (&self->parent);
  g_clear_object (&self->monitor);
  g_free (self->feedback);
  g_free (self->brightness_file);
  g_free (self->brightness_levels);
  g_free (self->dim_alphas);
  G_OBJECT_CLASS (cc_fingerprint_target_parent_class)->finalize (object);
}

static void
cc_fingerprint_target_class_init (CcFingerprintTargetClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = cc_fingerprint_target_dispose;
  G_OBJECT_CLASS (klass)->finalize = cc_fingerprint_target_finalize;
  cancelled_signal = g_signal_new ("cancelled", G_TYPE_FROM_CLASS (klass),
                                   G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
cancel_target (CcFingerprintTarget *self)
{
  g_autoptr (CcFingerprintTarget) keep_alive = g_object_ref (self);

  if (self->closed || self->stopping)
    return;
  if (!self->task && self->drawn &&
      g_signal_has_handler_pending (self, cancelled_signal, 0, TRUE))
    cc_fingerprint_target_begin_cleanup (self);
  else
    cc_fingerprint_target_close (self);
  g_signal_emit (self, cancelled_signal, 0);
}

static gboolean
read_surround_alpha (CcFingerprintTarget *self, double *alpha, GError **error)
{
  g_autofree char *text = NULL;
  guint64 brightness;
  gsize i;

  *alpha = 0;
  if (!self->brightness_file)
    return TRUE;
  if (!g_file_get_contents (self->brightness_file, &text, NULL, error) ||
      !g_ascii_string_to_unsigned (g_strstrip (text), 10, 0, 65535, &brightness, error))
    return FALSE;
  for (i = 0; i < self->dim_points; i++)
    if (brightness <= (guint64) self->brightness_levels[i])
      break;
  if (i == 0)
    *alpha = self->dim_alphas[0];
  else if (i == self->dim_points)
    *alpha = self->dim_alphas[i - 1];
  else
    {
      double fraction = (double) (brightness - self->brightness_levels[i - 1]) /
                        (self->brightness_levels[i] - self->brightness_levels[i - 1]);

      *alpha = self->dim_alphas[i - 1] +
               fraction * (self->dim_alphas[i] - self->dim_alphas[i - 1]);
    }
  *alpha /= 255.0;
  return TRUE;
}

static void
prepare_surround (CcFingerprintTarget *self)
{
  g_autoptr (GError) error = NULL;
  double alpha = 0;

  if (self->closed || self->stopping || !self->area)
    return;
  if (!read_surround_alpha (self, &alpha, &error))
    {
      cancel_target (self);
      return;
    }
  /* Keep compensation steady between samples: contact-driven changes add
   * another visible flash around the shorter panel illumination interval.
   */
  self->surround_alpha = alpha;
  gtk_widget_queue_draw (self->area);
}

static void
parent_changed (GtkWindow *parent, GParamSpec *spec, CcFingerprintTarget *self)
{
  if (self->window && (!gtk_window_is_active (parent) ||
                       !gtk_widget_get_visible (GTK_WIDGET (parent))))
    cancel_target (self);
}

static void
monitor_changed (GObject *monitor, GParamSpec *spec, CcFingerprintTarget *self)
{
  /* An active scan owns its original input region. Cancel cleanly before a
   * changed output layout could move that region away from the sensor.
   */
  if (self->window || !geometry_matches (self))
    cancel_target (self);
}

static void
monitors_changed (GListModel *monitors, guint position, guint removed, guint added, CcFingerprintTarget *self)
{
  cancel_target (self);
}

static void
screen_changed (GDBusConnection *connection, const char *sender, const char *path, const char *interface, const char *signal, GVariant *parameters, gpointer data)
{
  gboolean active;

  g_variant_get (parameters, "(b)", &active);
  if (active)
    cancel_target (CC_FINGERPRINT_TARGET (data));
}

static gboolean
target_expired (gpointer data)
{
  CcFingerprintTarget *self = data;

  self->expiry = 0;
  cancel_target (self);
  return G_SOURCE_REMOVE;
}

static void
cc_fingerprint_target_init (CcFingerprintTarget *self)
{
  g_weak_ref_init (&self->parent, NULL);
}

static void
fail_prepare (CcFingerprintTarget *self, GError *error)
{
  g_autoptr (GTask) task = g_steal_pointer (&self->task);

  cc_fingerprint_target_close (self);
  if (task)
    g_task_return_error (task, error);
  else
    g_error_free (error);
}

void
cc_fingerprint_target_set_feedback (CcFingerprintTarget *self,
                                    const char *message,
                                    gboolean accepted)
{
  g_return_if_fail (CC_IS_FINGERPRINT_TARGET (self));
  if (self->closed || self->stopping)
    return;
  g_free (self->feedback);
  self->feedback = g_strdup (message);
  self->accepted = accepted;
  if (self->area)
    gtk_widget_queue_draw (self->area);
}

/* Mirror the dialog's status near the placement target, above compensation.
 * This small, noninteractive cue remains readable at low panel brightness;
 * the native dialog still owns progress, finger selection and cancellation.
 */
static void
draw_feedback (CcFingerprintTarget *self, GtkWidget *widget, cairo_t *cr, int width, double scale)
{
  g_autoptr (PangoLayout) layout = NULL;
  int text_width, text_height;
  double left, top;

  if (!self->feedback || !*self->feedback)
    return;
  layout = gtk_widget_create_pango_layout (widget, self->feedback);
  pango_layout_set_width (layout, MAX (1, width - 48) * PANGO_SCALE);
  pango_layout_set_wrap (layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_alignment (layout, PANGO_ALIGN_CENTER);
  pango_layout_get_pixel_size (layout, &text_width, &text_height);
  left = (width - text_width) / 2.0;
  top = (double) (self->y - self->radius) / scale - text_height - 28;
  cairo_set_source_rgba (cr, 0, 0, 0, 0.90);
  cairo_rectangle (cr, left - 8, top - 8, text_width + 16, text_height + 16);
  cairo_fill (cr);
  if (self->accepted)
    cairo_set_source_rgb (cr, 0.33, 0.90, 0.58);
  else
    cairo_set_source_rgb (cr, 1, 1, 1);
  /* Pango centers the text inside its fixed layout width. */
  cairo_move_to (cr, 24, top);
  pango_cairo_show_layout (cr, layout);
}

static void
draw_target (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  CcFingerprintTarget *self = data;
  double scale = gdk_monitor_get_scale (self->monitor);

  if (!geometry_matches (self) || fabs (width * scale - self->width) >= scale ||
      fabs (height * scale - self->height) >= scale)
    return;
  /* Dim the existing Settings UI without replacing its controls. */
  cairo_set_source_rgba (cr, 0, 0, 0, self->surround_alpha);
  cairo_paint (cr);
  cairo_set_source_rgb (cr, 1, 1, 1);
  cairo_arc (cr, (double) self->x / scale, (double) self->y / scale,
             (double) self->radius / scale, 0, 2 * G_PI);
  cairo_fill (cr);
  /* Animate the surround without changing the sensor's illuminated area. */
  if (self->glow > 0)
    {
      cairo_set_source_rgba (cr, 1, 1, 1, self->glow * 0.6);
      cairo_set_line_width (cr, 5.0 / scale);
      cairo_arc (cr, (double) self->x / scale, (double) self->y / scale,
                 (self->radius + 6 + self->glow * 10) / scale, 0, 2 * G_PI);
      cairo_stroke (cr);
    }
  draw_feedback (self, GTK_WIDGET (area), cr, width, scale);
  self->drawn = TRUE;
}

static gboolean
animate_glow (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  CcFingerprintTarget *self = data;
  double progress = CLAMP ((gdk_frame_clock_get_frame_time (clock) - self->glow_start) / 120000.0, 0, 1);
  double eased = 1 - pow (1 - progress, 3);

  self->glow = self->glow_from + (self->glow_to - self->glow_from) * eased;
  gtk_widget_queue_draw (widget);
  if (progress < 1)
    return G_SOURCE_CONTINUE;
  self->glow_tick = 0;
  return G_SOURCE_REMOVE;
}

static void
set_glow (CcFingerprintTarget *self, gboolean pressed)
{
  if (self->closed || self->stopping || !self->area || !gtk_widget_get_mapped (self->area))
    return;
  if (self->glow_tick)
    gtk_widget_remove_tick_callback (self->area, self->glow_tick);
  self->glow_from = self->glow;
  self->glow_to = pressed ? 1 : 0;
  self->glow_start = gdk_frame_clock_get_frame_time (gtk_widget_get_frame_clock (self->area));
  self->glow_tick = gtk_widget_add_tick_callback (self->area, animate_glow, self, NULL);
}

static void
target_pressed (GtkGestureClick *gesture, int count, double x, double y, CcFingerprintTarget *self)
{
  double scale = gdk_monitor_get_scale (self->monitor);
  double dx = x * scale - self->x, dy = y * scale - self->y;

  if (dx * dx + dy * dy <= (double) self->radius * self->radius)
    set_glow (self, TRUE);
}

static void
target_released (GtkGestureClick *gesture, int count, double x, double y, CcFingerprintTarget *self)
{
  set_glow (self, FALSE);
}

static void
target_touch_cancelled (GtkGesture *gesture, GdkEventSequence *sequence, CcFingerprintTarget *self)
{
  set_glow (self, FALSE);
}

static gboolean
target_drawn (gpointer data)
{
  CcFingerprintTarget *self = data;
  g_autoptr (GtkWindow) parent = g_weak_ref_get (&self->parent);
  g_autoptr (GTask) task = NULL;

  self->ready_timeout = 0;
  if (!self->task)
    return G_SOURCE_REMOVE;
  if (!parent || !gtk_window_is_active (parent) || !geometry_matches (self) ||
      !self->drawn || !gtk_widget_get_mapped (GTK_WIDGET (self->window)))
    {
      fail_prepare (self, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED,
                                               "The fingerprint target is not visible"));
      return G_SOURCE_REMOVE;
    }
  task = g_steal_pointer (&self->task);
  if (g_task_return_error_if_cancelled (task))
    cc_fingerprint_target_close (self);
  else
    g_task_return_boolean (task, TRUE);
  return G_SOURCE_REMOVE;
}

static void
show_target (CcFingerprintTarget *self)
{
  g_autoptr (GtkWindow) parent = g_weak_ref_get (&self->parent);
  GtkWidget *area = gtk_drawing_area_new ();
  GtkGesture *press = gtk_gesture_click_new ();
  GdkSurface *surface;
  cairo_rectangle_int_t rectangle;
  cairo_region_t *region;
  double scale;

  if (parent && gtk_window_get_application (parent))
    {
      self->application = g_object_ref (gtk_window_get_application (parent));
      self->inhibitor = gtk_application_inhibit (self->application, parent,
                                                 GTK_APPLICATION_INHIBIT_IDLE, "Enrolling a fingerprint");
    }
  self->window = g_object_ref_sink (GTK_WINDOW (gtk_window_new ()));
  self->css = gtk_css_provider_new ();
  gtk_window_set_decorated (self->window, FALSE);
  gtk_widget_add_css_class (GTK_WIDGET (self->window), "fingerprint-target");
  gtk_css_provider_load_from_string (self->css,
                                     "window.fingerprint-target { background: transparent; box-shadow: none; }");
  gtk_style_context_add_provider_for_display (
      gtk_widget_get_display (GTK_WIDGET (self->window)), GTK_STYLE_PROVIDER (self->css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  gtk_layer_init_for_window (self->window);
  gtk_layer_set_namespace (self->window, "fingerprint-enrollment");
  gtk_layer_set_monitor (self->window, self->monitor);
  gtk_layer_set_layer (self->window, GTK_LAYER_SHELL_LAYER_OVERLAY);
  gtk_layer_set_keyboard_mode (self->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
  gtk_layer_set_exclusive_zone (self->window, -1);
  for (int edge = 0; edge < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; edge++)
    gtk_layer_set_anchor (self->window, edge, TRUE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (area), draw_target, self, NULL);
  self->area = area;
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (press), 0);
  g_signal_connect_object (press, "pressed", G_CALLBACK (target_pressed), self, 0);
  g_signal_connect_object (press, "released", G_CALLBACK (target_released), self, 0);
  g_signal_connect_object (press, "cancel", G_CALLBACK (target_touch_cancelled), self, 0);
  gtk_widget_add_controller (area, GTK_EVENT_CONTROLLER (press));
  gtk_window_set_child (self->window, area);
  gtk_widget_realize (GTK_WIDGET (self->window));
  surface = gtk_native_get_surface (GTK_NATIVE (self->window));
  scale = gdk_monitor_get_scale (self->monitor);
  rectangle = (cairo_rectangle_int_t) {
    .x = floor ((self->x - self->radius) / scale),
    .y = floor ((self->y - self->radius) / scale),
    .width = ceil ((self->x + self->radius) / scale) - floor ((self->x - self->radius) / scale),
    .height = ceil ((self->y + self->radius) / scale) - floor ((self->y - self->radius) / scale),
  };
  /* Consume touches over the sensor; leave the dialog's controls usable. */
  region = cairo_region_create_rectangle (&rectangle);
  gdk_surface_set_input_region (surface, region);
  cairo_region_destroy (region);
  gtk_widget_set_visible (GTK_WIDGET (self->window), TRUE);
  prepare_surround (self);
  if (self->closed || self->stopping)
    return;
  self->ready_timeout = g_timeout_add (500, target_drawn, self);
  self->expiry = g_timeout_add_seconds (300, target_expired, self);
}

static gboolean
wait_for_parent (gpointer data)
{
  CcFingerprintTarget *self = data;
  g_autoptr (GtkWindow) parent = g_weak_ref_get (&self->parent);

  if (!self->task)
    return G_SOURCE_REMOVE;
  if (g_cancellable_is_cancelled (g_task_get_cancellable (self->task)))
    {
      self->ready_timeout = 0;
      cc_fingerprint_target_close (self);
      return G_SOURCE_REMOVE;
    }
  if (parent && gtk_window_is_active (parent) &&
      gtk_widget_get_visible (GTK_WIDGET (parent)) && geometry_matches (self))
    {
      self->ready_timeout = 0;
      show_target (self);
      return G_SOURCE_REMOVE;
    }
  /* Let the authorization prompt return focus, without drawing over another app. */
  if (parent && ++self->focus_waits < 50)
    return G_SOURCE_CONTINUE;
  self->ready_timeout = 0;
  fail_prepare (self, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                           "Return to Settings before enrolling"));
  return G_SOURCE_REMOVE;
}

static void
authorized (GObject *object, GAsyncResult *result, gpointer data)
{
  g_autoptr (CcFingerprintTarget) self = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (
      G_DBUS_CONNECTION (object), result, &error);
  g_autoptr (GVariant) details = NULL;
  gboolean allowed, challenge;

  if (!self->task)
    return;
  if (!reply)
    {
      fail_prepare (self, g_steal_pointer (&error));
      return;
    }
  g_variant_get (reply, "((bb@a{ss}))", &allowed, &challenge, &details);
  if (!allowed)
    {
      fail_prepare (self, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                                               "Fingerprint enrollment was not authorized"));
      return;
    }
  self->ready_timeout = g_timeout_add (20, wait_for_parent, self);
}

void
cc_fingerprint_target_prepare (CcFingerprintTarget *self, GDBusConnection *connection, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  GVariantBuilder subject;
  g_autoptr (GCancellable) local_cancel = NULL;

  g_return_if_fail (!self->task && !self->window && !self->closed);
  if (!cancellable)
    cancellable = local_cancel = g_cancellable_new ();
  self->task = g_task_new (self, cancellable, callback, data);
  g_variant_builder_init (&subject, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&subject, "{sv}", "name",
                         g_variant_new_string (g_dbus_connection_get_unique_name (connection)));
  /* Authorize the same bus caller that will issue EnrollStart, before drawing. */
  g_dbus_connection_call (connection, "org.freedesktop.PolicyKit1",
                          "/org/freedesktop/PolicyKit1/Authority", "org.freedesktop.PolicyKit1.Authority",
                          "CheckAuthorization", g_variant_new ("((sa{sv})sa{ss}us)", "system-bus-name", &subject, "net.reactivated.fprint.device.enroll", NULL, 1, ""),
                          G_VARIANT_TYPE ("((bba{ss}))"), G_DBUS_CALL_FLAGS_ALLOW_INTERACTIVE_AUTHORIZATION,
                          300000, cancellable, authorized, g_object_ref (self));
}

gboolean
cc_fingerprint_target_prepare_finish (CcFingerprintTarget *self, GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

void
cc_fingerprint_target_begin_cleanup (CcFingerprintTarget *self)
{
  if (!self->closed)
    self->stopping = TRUE;
}

void
cc_fingerprint_target_close (CcFingerprintTarget *self)
{
  self->closed = TRUE;
  g_clear_handle_id (&self->ready_timeout, g_source_remove);
  g_clear_handle_id (&self->expiry, g_source_remove);
  if (self->screen_subscription)
    {
      g_dbus_connection_signal_unsubscribe (self->session, self->screen_subscription);
      self->screen_subscription = 0;
    }
  g_clear_object (&self->session);
  if (self->inhibitor)
    {
      gtk_application_uninhibit (self->application, self->inhibitor);
      self->inhibitor = 0;
    }
  g_clear_object (&self->application);
  if (self->task)
    {
      g_autoptr (GTask) task = g_steal_pointer (&self->task);

      g_cancellable_cancel (g_task_get_cancellable (task));
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "Fingerprint target closed");
    }
  if (self->window)
    {
      if (self->glow_tick)
        gtk_widget_remove_tick_callback (self->area, self->glow_tick);
      self->glow_tick = 0;
      gtk_style_context_remove_provider_for_display (
          gtk_widget_get_display (GTK_WIDGET (self->window)), GTK_STYLE_PROVIDER (self->css));
      gtk_window_destroy (self->window);
      g_clear_object (&self->window);
      self->area = NULL;
    }
  g_clear_object (&self->css);
}

static gboolean
load_illumination (CcFingerprintTarget *self, GKeyFile *file, GError **error)
{
  gsize alphas;
  double unused;

  if (!g_key_file_has_group (file, "Illumination"))
    return TRUE;
  self->brightness_file = g_key_file_get_string (file, "Illumination", "BrightnessFile", error);
  if (!self->brightness_file)
    return FALSE;
  self->brightness_levels = g_key_file_get_integer_list (file, "Illumination", "BrightnessLevels",
                                                         &self->dim_points, error);
  if (!self->brightness_levels)
    return FALSE;
  self->dim_alphas = g_key_file_get_integer_list (file, "Illumination", "DimAlphas", &alphas, error);
  if (!self->dim_alphas)
    return FALSE;
  if (!g_path_is_absolute (self->brightness_file) || self->dim_points < 2 ||
      self->dim_points > 128 || self->dim_points != alphas)
    goto invalid;
  for (gsize i = 0; i < self->dim_points; i++)
    if (self->brightness_levels[i] < 0 || self->brightness_levels[i] > 65535 ||
        self->dim_alphas[i] < 0 || self->dim_alphas[i] > 255 ||
        (i && self->brightness_levels[i] <= self->brightness_levels[i - 1]))
      goto invalid;
  return read_surround_alpha (self, &unused, error);

invalid:
  g_set_error_literal (error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE,
                       "Invalid fingerprint illumination configuration");
  return FALSE;
}

CcFingerprintTarget *
cc_fingerprint_target_new (GtkWindow *parent, const char *device_name, GError **error)
{
  g_autoptr (GKeyFile) file = g_key_file_new ();
  g_autoptr (CcFingerprintTarget) self = NULL;
  g_autofree char *name = NULL;
  const char *keys[] = { "Width", "Height", "X", "Y", "Radius" };
  int values[G_N_ELEMENTS (keys)];
  GListModel *monitors;

  g_return_val_if_fail (GTK_IS_WINDOW (parent), NULL);
  if (!g_file_test (TARGET_CONFIG, G_FILE_TEST_EXISTS))
    return NULL;
  if (!g_key_file_load_from_file (file, TARGET_CONFIG, G_KEY_FILE_NONE, error))
    return NULL;
  name = g_key_file_get_string (file, "Sensor", "Name", error);
  if (!name || g_strcmp0 (name, device_name))
    return NULL;
  for (guint i = 0; i < G_N_ELEMENTS (keys); i++)
    {
      g_autoptr (GError) local_error = NULL;

      values[i] = g_key_file_get_integer (file, "Sensor", keys[i], &local_error);
      if (local_error)
        {
          g_propagate_error (error, g_steal_pointer (&local_error));
          return NULL;
        }
      if (values[i] <= 0 || values[i] > 32768)
        goto invalid;
    }
  if (values[2] < values[4] || values[3] < values[4] ||
      values[2] + values[4] > values[0] || values[3] + values[4] > values[1])
    goto invalid;
  monitors = gdk_display_get_monitors (gtk_widget_get_display (GTK_WIDGET (parent)));
  if (g_list_model_get_n_items (monitors) != 1 || !gtk_layer_is_supported ())
    goto invalid;
  self = g_object_new (CC_TYPE_FINGERPRINT_TARGET, NULL);
  g_weak_ref_set (&self->parent, parent);
  self->monitor = g_list_model_get_item (monitors, 0);
  self->width = values[0];
  self->height = values[1];
  self->x = values[2];
  self->y = values[3];
  self->radius = values[4];
  if (!geometry_matches (self))
    goto invalid;
  if (!load_illumination (self, file, error))
    return NULL;
  self->session = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, error);
  if (!self->session)
    return NULL;
  self->screen_subscription = g_dbus_connection_signal_subscribe (self->session,
                                                                  "org.gnome.ScreenSaver", "org.gnome.ScreenSaver", "ActiveChanged",
                                                                  "/org/gnome/ScreenSaver", NULL, G_DBUS_SIGNAL_FLAGS_NONE, screen_changed, self, NULL);
  g_signal_connect_object (parent, "notify::is-active", G_CALLBACK (parent_changed), self, 0);
  g_signal_connect_object (parent, "notify::visible", G_CALLBACK (parent_changed), self, 0);
  g_signal_connect_object (self->monitor, "notify::geometry", G_CALLBACK (monitor_changed), self, 0);
  g_signal_connect_object (self->monitor, "notify::scale-factor", G_CALLBACK (monitor_changed), self, 0);
  g_signal_connect_object (self->monitor, "notify::scale", G_CALLBACK (monitor_changed), self, 0);
  g_signal_connect_object (monitors, "items-changed", G_CALLBACK (monitors_changed), self, 0);
  return g_steal_pointer (&self);
invalid:
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                       "Use the configured fingerprint display in portrait");
  return NULL;
}
