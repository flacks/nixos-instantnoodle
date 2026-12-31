/* SPDX-License-Identifier: GPL-3.0-or-later */
#define G_LOG_DOMAIN "phosh-fingerprint"
#include "fingerprint.h"
#include <glib/gi18n.h>
#include <math.h>
#include <signal.h>

#ifndef FINGERPRINT_HELPER
#define FINGERPRINT_HELPER "@FINGERPRINT_HELPER@"
#endif
#define FINGERPRINT_SCHEMA "mobi.phosh.fingerprint"
#define COOLDOWN_USEC (G_USEC_PER_SEC / 2)

struct _PhoshFingerprint {
  GtkButton    parent;
  GSubprocess *child;
  GCancellable *enrollment_query;
  GtkWidget   *label;
  GtkWidget   *mask;
  GtkWidget   *hint;
  guint        layout_idle;
  gboolean     paging;
  gboolean     mask_painted;
  gboolean     scan_active;
  guint        start_timer;
  guint        show_idle;
  guint        attempts;
  guint        attempt_limit;
  gint64       retry_after;
  gboolean     allowed;
  gboolean     enrolled;
  gboolean     armed;
  gboolean     painted;
  int          width, height, x, y, radius;
  double       scale;
};

G_DEFINE_TYPE (PhoshFingerprint, phosh_fingerprint, GTK_TYPE_BUTTON)

enum {
  PROP_0,
  PROP_SCAN_ACTIVE,
  PROP_LAST_PROP
};
static GParamSpec *props[PROP_LAST_PROP];

static guint authenticated_signal, rejected_signal;

static gboolean
mask_draw (GtkWidget *widget, cairo_t *cr, PhoshFingerprint *self)
{
  int width = gtk_widget_get_allocated_width (widget);
  double scale = self->scale;
  const char *text = self->armed ? _("Reading fingerprint…") : _("Finishing scan…");
  g_autoptr (PangoLayout) layout = gtk_widget_create_pango_layout (widget, text);

  cairo_set_source_rgb (cr, 0, 0, 0);
  cairo_paint (cr);
  pango_layout_set_width (layout, width * PANGO_SCALE);
  pango_layout_set_alignment (layout, PANGO_ALIGN_CENTER);
  cairo_set_source_rgb (cr, 0.18, 0.18, 0.18);
  cairo_move_to (cr, 0, MAX (12, (self->y - self->radius) / scale - 48));
  pango_cairo_show_layout (cr, layout);
  self->mask_painted = TRUE;
  return TRUE;
}

static void
update_label_visibility (PhoshFingerprint *self)
{
  gtk_widget_set_visible (self->label,
                          gtk_widget_get_visible (GTK_WIDGET (self)) &&
                          !self->armed && !self->child &&
                          *gtk_label_get_text (GTK_LABEL (self->label)));
}

/* The optical target cannot follow a scrolling tray. Reserve the space above
 * the bottom swipe hint instead. Include the taller of the two prompts even
 * while idle so a failed attempt never scrolls the notifications. */
static gboolean
reserve_reader_space (gpointer data)
{
  PhoshFingerprint *self = data;
  GtkWidget *overlay = gtk_widget_get_parent (GTK_WIDGET (self));
  const char *messages[] = { _("Try again"), _("Use PIN") };
  int width, top, footer, prompt = 0;

  self->layout_idle = 0;
  if (self->paging || self->enrollment_query)
    return G_SOURCE_REMOVE;
  if (!overlay || !gtk_widget_get_visible (GTK_WIDGET (self))) {
    gtk_widget_set_margin_top (self->hint, 0);
    return G_SOURCE_REMOVE;
  }
  width = gtk_widget_get_allocated_width (overlay);
  top = floor ((self->y - self->radius) * (double) width / self->width);
  for (guint i = 0; i < G_N_ELEMENTS (messages); i++) {
    g_autoptr (PangoLayout) layout = gtk_widget_create_pango_layout (self->label, messages[i]);
    int height;

    pango_layout_set_wrap (layout, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_width (layout, MAX (1, width - 32 - 24) * PANGO_SCALE);
    pango_layout_get_pixel_size (layout, NULL, &height);
    prompt = MAX (prompt, height);
  }
  /* The preferred height includes our own margin. Keep the swipe hint in its
   * original position. Allow 8px label padding and 8px above the button. */
  gtk_widget_get_preferred_height_for_width (self->hint, width, NULL, &footer);
  footer -= gtk_widget_get_margin_top (self->hint);
  gtk_widget_set_margin_top (self->hint, MAX (0, gtk_widget_get_allocated_height (overlay) -
                                              footer - top + prompt + 16));
  return G_SOURCE_REMOVE;
}

static void
queue_reader_space (PhoshFingerprint *self)
{
  /* A resize requested inside size-allocate can be lost. */
  if (self->hint && !self->layout_idle)
    self->layout_idle = g_idle_add (reserve_reader_space, self);
}

void
phosh_fingerprint_set_paging (PhoshFingerprint *self, gboolean paging)
{
  if (self->paging == paging)
    return;
  self->paging = paging;
  queue_reader_space (self);
}

void
phosh_fingerprint_attach_hint (PhoshFingerprint *self, GtkWidget *hint)
{
  g_return_if_fail (!self->hint);
  self->hint = g_object_ref (hint);
  g_signal_connect_swapped (self, "notify::visible", G_CALLBACK (queue_reader_space), self);
  g_signal_connect_swapped (self, "size-allocate", G_CALLBACK (queue_reader_space), self);
}

static gboolean
position_label (GtkOverlay *overlay, GtkWidget *widget,
                GtkAllocation *allocation, PhoshFingerprint *self)
{
  int width = gtk_widget_get_allocated_width (GTK_WIDGET (overlay));
  double scale = (double) self->width / MAX (1, width);
  int height;

  if (widget != self->label)
    return FALSE;
  /* The label is an independent, non-interactive overlay. Its size must not
   * enlarge the physical scan target or be clipped to the sensor's diameter.
   */
  gtk_widget_get_preferred_width (widget, NULL, &allocation->width);
  allocation->width = MIN (allocation->width, MAX (1, width - 32));
  allocation->x = (width - allocation->width) / 2;
  gtk_widget_get_preferred_height_for_width (widget, allocation->width, NULL, &height);
  /* This sibling can be allocated before the target. Use this allocation's
   * viewport, not the scale cached by the target's previous allocation.
   */
  allocation->y = MAX (0, (int) floor ((self->y - self->radius) / scale) - height - 8);
  allocation->height = height;
  return TRUE;
}

void
phosh_fingerprint_attach_mask (PhoshFingerprint *self, GtkOverlay *overlay)
{
  g_return_if_fail (!self->mask);
  self->mask = g_object_ref_sink (gtk_drawing_area_new ());
  gtk_widget_set_no_show_all (self->mask, TRUE);
  gtk_widget_set_hexpand (self->mask, TRUE);
  gtk_widget_set_vexpand (self->mask, TRUE);
  gtk_overlay_add_overlay (overlay, self->mask);
  gtk_overlay_set_overlay_pass_through (overlay, self->mask, TRUE);
  g_signal_connect_object (self->mask, "draw", G_CALLBACK (mask_draw), self, 0);
  gtk_overlay_add_overlay (overlay, self->label);
  gtk_overlay_set_overlay_pass_through (overlay, self->label, TRUE);
  g_signal_connect_object (overlay, "get-child-position", G_CALLBACK (position_label), self, 0);
}

static void
update_mask (PhoshFingerprint *self)
{
  gboolean required = self->armed || self->child;

  if (!self->mask)
    return;
  if (!required || !gtk_widget_get_visible (self->mask))
    self->mask_painted = FALSE;
  gtk_widget_set_visible (self->mask, required);
  update_label_visibility (self);
  if (required)
    gtk_widget_queue_draw (self->mask);
  if (self->scan_active != required) {
    self->scan_active = required;
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_SCAN_ACTIVE]);
  }
}

static gboolean
attempts_exhausted (PhoshFingerprint *self)
{
  return self->attempt_limit != 0 && self->attempts >= self->attempt_limit;
}

static void
update_feedback (PhoshFingerprint *self, gboolean rejected)
{
  const char *text = attempts_exhausted (self) ? _("Use PIN") :
    rejected ? _("Try again") : "";
  GtkWidget *icon;

  if (!self->label)
    return;
  icon = gtk_bin_get_child (GTK_BIN (self));
  if (icon)
    gtk_style_context_remove_class (gtk_widget_get_style_context (icon), "retry");
  gtk_label_set_text (GTK_LABEL (self->label), text);
  atk_object_set_description (gtk_widget_get_accessible (GTK_WIDGET (self)), text);
  update_label_visibility (self);
}

static void
scan_rejected (PhoshFingerprint *self)
{
  GtkWidget *icon = gtk_bin_get_child (GTK_BIN (self));

  if (icon) {
    GtkStyleContext *style = gtk_widget_get_style_context (icon);
    gboolean animate = FALSE;

    g_object_get (gtk_widget_get_settings (icon), "gtk-enable-animations", &animate, NULL);
    if (animate)
      gtk_style_context_add_class (style, "retry");
  }
  g_signal_emit (self, rejected_signal, 0);
}

static gboolean
can_authenticate (PhoshFingerprint *self)
{
  return self->allowed && self->enrolled && gtk_widget_get_mapped (GTK_WIDGET (self)) &&
         gtk_widget_is_sensitive (GTK_WIDGET (self));
}

void
phosh_fingerprint_cancel (PhoshFingerprint *self)
{
  self->armed = FALSE;
  g_clear_handle_id (&self->start_timer, g_source_remove);
  if (self->child)
    g_subprocess_send_signal (self->child, SIGINT);
  update_feedback (self, FALSE);
  update_mask (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
helper_finished (GObject *source, GAsyncResult *result, gpointer data)
{
  GWeakRef *weak = data;
  g_autoptr (PhoshFingerprint) self = g_weak_ref_get (weak);
  g_autoptr (GError) error = NULL;
  gboolean success, cancelled;

  success = g_subprocess_wait_check_finish (G_SUBPROCESS (source), result, &error);
  g_weak_ref_clear (weak);
  g_free (weak);
  if (!self)
    return;
  if (self->child != G_SUBPROCESS (source))
    return;
  cancelled = !self->armed;
  success = success && self->armed && can_authenticate (self);
  self->armed = FALSE;
  self->retry_after = g_get_monotonic_time () + COOLDOWN_USEC;
  g_clear_object (&self->child);
  update_mask (self);
  update_feedback (self, !success && !cancelled);
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (success) {
    g_message ("Fingerprint PAM authentication and account check succeeded");
    g_signal_emit (self, authenticated_signal, 0);
  } else if (!cancelled && can_authenticate (self)) {
    if (g_subprocess_get_if_exited (G_SUBPROCESS (source)))
      scan_rejected (self);
    gtk_widget_set_tooltip_text (GTK_WIDGET (self), attempts_exhausted (self) ?
                                 "Use your PIN to unlock" :
                                 "Fingerprint not accepted; try again or use your PIN");
  }
}

static gboolean
start_authentication (gpointer data)
{
  PhoshFingerprint *self = data;
  g_autoptr (GError) error = NULL;
  GWeakRef *weak;

  self->start_timer = 0;
  if (!self->armed || !self->painted || !self->mask ||
      !self->mask_painted || !gtk_widget_get_mapped (self->mask) || !can_authenticate (self)) {
    phosh_fingerprint_cancel (self);
    return G_SOURCE_REMOVE;
  }
  gdk_display_sync (gtk_widget_get_display (GTK_WIDGET (self)));
  self->child = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_SILENCE,
                                  &error, FINGERPRINT_HELPER, NULL);
  if (!self->child) {
    self->armed = FALSE;
    update_mask (self);
    self->retry_after = g_get_monotonic_time () + COOLDOWN_USEC;
    gtk_widget_queue_draw (GTK_WIDGET (self));
    update_feedback (self, TRUE);
    g_warning ("Could not start fingerprint authentication: %s", error->message);
    return G_SOURCE_REMOVE;
  }
  if (self->attempt_limit != 0)
    self->attempts++;
  weak = g_new0 (GWeakRef, 1);
  g_weak_ref_init (weak, self);
  /* Never cancel this wait: always reap the helper, even after UI cancellation. */
  g_subprocess_wait_check_async (self->child, NULL, helper_finished, weak);
  return G_SOURCE_REMOVE;
}

static void
pressed (GtkButton *button)
{
  PhoshFingerprint *self = PHOSH_FINGERPRINT (button);

  if (!can_authenticate (self) || self->child || self->start_timer ||
      attempts_exhausted (self) || g_get_monotonic_time () < self->retry_after)
    return;
  self->armed = TRUE;
  self->painted = FALSE;
  update_mask (self);
  update_feedback (self, FALSE);
  gtk_widget_queue_draw (GTK_WIDGET (self));
  /* Give the solid white target a frame before asking the sensor to capture. */
  self->start_timer = g_timeout_add (150, start_authentication, self);
}

static void
released (PhoshFingerprint *self)
{
  /* Once a result is visible, lifting the finger must not erase it. */
  if (self->armed || self->child || self->start_timer)
    phosh_fingerprint_cancel (self);
}

static gboolean
fingerprint_draw (GtkWidget *widget, cairo_t *cr)
{
  PhoshFingerprint *self = PHOSH_FINGERPRINT (widget);
  if (self->armed || self->child) {
    double x = self->x / self->scale - floor ((self->x - self->radius) / self->scale);
    double y = self->y / self->scale - floor ((self->y - self->radius) / self->scale);

    cairo_arc (cr, x, y, self->radius / self->scale, 0, 2 * G_PI);
    cairo_set_source_rgb (cr, 1, 1, 1);
    cairo_fill (cr);
    self->painted = TRUE;
  } else {
    GTK_WIDGET_CLASS (phosh_fingerprint_parent_class)->draw (widget, cr);
  }
  return TRUE;
}

static gboolean
show_target (gpointer data)
{
  PhoshFingerprint *self = data;

  self->show_idle = 0;
  if (self->allowed && self->enrolled)
    gtk_widget_show (GTK_WIDGET (self));
  return G_SOURCE_REMOVE;
}

static void
update_visibility (PhoshFingerprint *self)
{
  if (!self->allowed || !self->enrolled) {
    g_clear_handle_id (&self->show_idle, g_source_remove);
    phosh_fingerprint_cancel (self);
    gtk_widget_hide (GTK_WIDGET (self));
  } else if (!gtk_widget_get_visible (GTK_WIDGET (self)) && !self->show_idle) {
    /* The lockscreen checks geometry from size-allocate. Showing an overlay
     * there can lose its allocation request and leave a mapped 1x1 target.
     * Defer showing until after layout; hiding and cancellation stay immediate.
     */
    self->show_idle = g_idle_add (show_target, self);
  }
}

typedef struct {
  GWeakRef owner;
  GCancellable *cancellable;
  GDBusConnection *bus;
} EnrollmentQuery;

static void
enrollment_query_finished (EnrollmentQuery *query, gboolean enrolled)
{
  g_autoptr (PhoshFingerprint) self = g_weak_ref_get (&query->owner);

  if (self && self->enrollment_query == query->cancellable &&
      !g_cancellable_is_cancelled (query->cancellable)) {
    g_clear_object (&self->enrollment_query);
    self->enrolled = enrolled;
    update_visibility (self);
    if (!enrolled)
      queue_reader_space (self);
  }
  g_weak_ref_clear (&query->owner);
  g_clear_object (&query->cancellable);
  g_clear_object (&query->bus);
  g_free (query);
}

static void
enrolled_fingers_ready (GObject *source, GAsyncResult *result, gpointer data)
{
  EnrollmentQuery *query = data;
  g_autoptr (GVariant) reply =
    g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, NULL);
  g_autoptr (GVariant) fingers = reply ? g_variant_get_child_value (reply, 0) : NULL;

  /* Missing service/device, empty enrollment and policy errors all hide the
   * affordance. This is only a UI hint; PAM remains the authentication gate.
   */
  enrollment_query_finished (query, fingers && g_variant_n_children (fingers) > 0);
}

static void
fingerprint_device_ready (GObject *source, GAsyncResult *result, gpointer data)
{
  EnrollmentQuery *query = data;
  g_autoptr (GVariant) reply =
    g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, NULL);
  const char *device;

  if (!reply || g_cancellable_is_cancelled (query->cancellable)) {
    enrollment_query_finished (query, FALSE);
    return;
  }
  g_variant_get (reply, "(&o)", &device);
  g_dbus_connection_call (query->bus, "net.reactivated.Fprint", device,
    "net.reactivated.Fprint.Device", "ListEnrolledFingers",
    g_variant_new ("(s)", g_get_user_name ()), G_VARIANT_TYPE ("(as)"),
    G_DBUS_CALL_FLAGS_NONE, 5000, query->cancellable, enrolled_fingers_ready, query);
}

static void
fingerprint_bus_ready (GObject *source, GAsyncResult *result, gpointer data)
{
  EnrollmentQuery *query = data;

  (void) source;
  query->bus = g_bus_get_finish (result, NULL);
  if (!query->bus || g_cancellable_is_cancelled (query->cancellable)) {
    enrollment_query_finished (query, FALSE);
    return;
  }
  g_dbus_connection_call (query->bus, "net.reactivated.Fprint",
    "/net/reactivated/Fprint/Manager", "net.reactivated.Fprint.Manager",
    "GetDefaultDevice", NULL, G_VARIANT_TYPE ("(o)"),
    G_DBUS_CALL_FLAGS_NONE, 5000, query->cancellable, fingerprint_device_ready, query);
}

static void
cancel_enrollment_query (PhoshFingerprint *self)
{
  if (self->enrollment_query)
    g_cancellable_cancel (self->enrollment_query);
  g_clear_object (&self->enrollment_query);
}

void
phosh_fingerprint_set_allowed (PhoshFingerprint *self, gboolean allowed)
{
  gboolean changed = self->allowed != allowed;

  self->allowed = allowed;
  if (!allowed) {
    cancel_enrollment_query (self);
    self->enrolled = FALSE;
  } else if (changed) {
    EnrollmentQuery *query = g_new0 (EnrollmentQuery, 1);

    /* Refresh on lock/wake, without claiming or scanning the reader. Keep the
     * target hidden until this user's enrolled fingers have been confirmed.
     */
    self->enrolled = FALSE;
    self->enrollment_query = g_cancellable_new ();
    query->cancellable = g_object_ref (self->enrollment_query);
    g_weak_ref_init (&query->owner, self);
    g_bus_get (G_BUS_TYPE_SYSTEM, query->cancellable, fingerprint_bus_ready, query);
  }
  update_visibility (self);
  if (changed && !allowed)
    queue_reader_space (self);
}

gboolean
phosh_fingerprint_position (PhoshFingerprint *self, int width, int height,
                            double scale, GtkAllocation *allocation)
{
  if (!isfinite (scale) || scale < 1 || width <= 0 || height <= 0 ||
      fabs (width * scale - self->width) >= scale ||
      fabs (height * scale - self->height) >= scale)
    return FALSE;
  if (self->scale != scale && (self->armed || self->child))
    phosh_fingerprint_cancel (self);
  self->scale = scale;
  allocation->x = floor ((self->x - self->radius) / scale);
  allocation->y = floor ((self->y - self->radius) / scale);
  allocation->width = ceil ((self->x + self->radius) / scale) - allocation->x;
  allocation->height = ceil ((self->y + self->radius) / scale) - allocation->y;
  return TRUE;
}

static void
fingerprint_unmap (GtkWidget *widget)
{
  phosh_fingerprint_cancel (PHOSH_FINGERPRINT (widget));
  GTK_WIDGET_CLASS (phosh_fingerprint_parent_class)->unmap (widget);
}

static void
fingerprint_destroy (GtkWidget *widget)
{
  PhoshFingerprint *self = PHOSH_FINGERPRINT (widget);

  g_clear_handle_id (&self->show_idle, g_source_remove);
  cancel_enrollment_query (self);
  phosh_fingerprint_cancel (self);
  GTK_WIDGET_CLASS (phosh_fingerprint_parent_class)->destroy (widget);
  g_clear_handle_id (&self->layout_idle, g_source_remove);
}

static void
fingerprint_dispose (GObject *object)
{
  PhoshFingerprint *self = PHOSH_FINGERPRINT (object);

  g_clear_handle_id (&self->show_idle, g_source_remove);
  cancel_enrollment_query (self);
  phosh_fingerprint_cancel (self);
  g_clear_object (&self->child);
  g_clear_object (&self->label);
  g_clear_object (&self->mask);
  g_clear_handle_id (&self->layout_idle, g_source_remove);
  g_clear_object (&self->hint);
  G_OBJECT_CLASS (phosh_fingerprint_parent_class)->dispose (object);
}

static void
fingerprint_get_property (GObject *object, guint property_id,
                          GValue *value, GParamSpec *pspec)
{
  PhoshFingerprint *self = PHOSH_FINGERPRINT (object);

  switch (property_id) {
  case PROP_SCAN_ACTIVE:
    g_value_set_boolean (value, self->scan_active);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
  }
}

static void
phosh_fingerprint_class_init (PhoshFingerprintClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = fingerprint_dispose;
  object_class->get_property = fingerprint_get_property;
  widget_class->draw = fingerprint_draw;
  widget_class->unmap = fingerprint_unmap;
  widget_class->destroy = fingerprint_destroy;
  props[PROP_SCAN_ACTIVE] =
    g_param_spec_boolean ("scan-active", "", "", FALSE,
                          G_PARAM_READABLE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  g_object_class_install_properties (object_class, PROP_LAST_PROP, props);
  rejected_signal = g_signal_new ("rejected", G_TYPE_FROM_CLASS (klass),
                                 G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                 G_TYPE_NONE, 0);
  authenticated_signal = g_signal_new ("authenticated", G_TYPE_FROM_CLASS (klass),
                                       G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 0);
}

static void
phosh_fingerprint_init (PhoshFingerprint *self)
{
  g_autoptr (GtkCssProvider) style = gtk_css_provider_new ();
  GtkWidget *icon = gtk_image_new_from_icon_name ("auth-fingerprint-symbolic",
                                                GTK_ICON_SIZE_DIALOG);

  /* Inset only the resting surface. Keep the full button sensitive and the
   * optical mask independent of the shell palette and decoration. */
  gtk_css_provider_load_from_data (style,
                                   "button { padding: 0; margin: 0; border: 8px solid transparent;"
                                   " min-width: 0; min-height: 0; border-radius: 50%;"
                                   " background: alpha(@phosh_button_bg_color, 0.78);"
                                   " background-clip: padding-box; box-shadow: none; }"
                                   "label { border-radius: 12px; padding: 4px 12px;"
                                   " background: alpha(@phosh_button_bg_color, 0.9);"
                                   " color: @phosh_fg_color; font-weight: 500; text-shadow: none; }"
                                   "image { color: @phosh_fg_color; -gtk-icon-shadow: none; }"
                                   "image.retry { animation: retry-shake 240ms ease-out; }"
                                   "@keyframes retry-shake {"
                                   " 0% { -gtk-icon-transform: translateX(0); }"
                                   " 20% { -gtk-icon-transform: translateX(-4px); }"
                                   " 45% { -gtk-icon-transform: translateX(4px); }"
                                   " 70% { -gtk-icon-transform: translateX(-2px); }"
                                   " 100% { -gtk-icon-transform: translateX(0); } }",
                                   -1, NULL);
  gtk_style_context_add_provider (gtk_widget_get_style_context (GTK_WIDGET (self)),
                                  GTK_STYLE_PROVIDER (style),
                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 40);
  gtk_widget_set_halign (icon, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (icon, GTK_ALIGN_CENTER);
  gtk_container_add (GTK_CONTAINER (self), icon);
  self->label = g_object_ref_sink (gtk_label_new (NULL));
  self->scale = 1;
  gtk_widget_set_halign (self->label, GTK_ALIGN_FILL);
  gtk_widget_set_valign (self->label, GTK_ALIGN_CENTER);
  gtk_label_set_line_wrap (GTK_LABEL (self->label), TRUE);
  gtk_label_set_line_wrap_mode (GTK_LABEL (self->label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_justify (GTK_LABEL (self->label), GTK_JUSTIFY_CENTER);
  gtk_widget_set_no_show_all (self->label, TRUE);
  gtk_style_context_add_provider (gtk_widget_get_style_context (self->label),
                                  GTK_STYLE_PROVIDER (style), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  gtk_style_context_add_provider (gtk_widget_get_style_context (icon),
                                  GTK_STYLE_PROVIDER (style), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  gtk_widget_show (icon);
  update_feedback (self, FALSE);
  gtk_widget_set_no_show_all (GTK_WIDGET (self), TRUE);
  gtk_widget_set_tooltip_text (GTK_WIDGET (self), "Hold your finger here to unlock");
  atk_object_set_name (gtk_widget_get_accessible (GTK_WIDGET (self)), "Unlock with fingerprint");
  g_signal_connect (self, "pressed", G_CALLBACK (pressed), NULL);
  g_signal_connect_swapped (self, "released", G_CALLBACK (released), self);
  g_signal_connect_swapped (self, "notify::visible", G_CALLBACK (update_label_visibility), self);
}

/* A missing plugin schema must leave the ordinary PIN lock screen usable. */
static PhoshFingerprint *
new_reader (GSettingsSchemaSource *source)
{
  g_autoptr (GSettingsSchema) schema = NULL;
  g_autoptr (GSettings) settings = NULL;
  PhoshFingerprint *self;

  if (!source)
    return NULL;
  schema = g_settings_schema_source_lookup (source, FINGERPRINT_SCHEMA, TRUE);
  if (!schema || !g_settings_schema_has_key (schema, "max-attempts") ||
      !g_settings_schema_has_key (schema, "unlimited-attempts"))
    return NULL;

  settings = g_settings_new_full (schema, NULL, NULL);
  self = g_object_new (PHOSH_TYPE_FINGERPRINT, NULL);
  /* Keep the policy fixed until this lock screen is destroyed. Waking or
   * returning from the PIN page must not reset an exhausted allowance. */
  self->attempt_limit = g_settings_get_boolean (settings, "unlimited-attempts")
                        ? 0 : g_settings_get_uint (settings, "max-attempts");
  return self;
}

GtkWidget *
phosh_fingerprint_new (void)
{
  g_autoptr (GKeyFile) config = g_key_file_new ();
  g_autoptr (PhoshFingerprint) self = NULL;

  if (!g_key_file_load_from_file (config, "/etc/phosh/fingerprint.ini", G_KEY_FILE_NONE, NULL))
    return NULL;
  self = new_reader (g_settings_schema_source_get_default ());
  if (!self)
    return NULL;
  g_object_ref_sink (self);
  self->width = g_key_file_get_integer (config, "Sensor", "Width", NULL);
  self->height = g_key_file_get_integer (config, "Sensor", "Height", NULL);
  self->x = g_key_file_get_integer (config, "Sensor", "X", NULL);
  self->y = g_key_file_get_integer (config, "Sensor", "Y", NULL);
  self->radius = g_key_file_get_integer (config, "Sensor", "Radius", NULL);
  if (self->width <= 0 || self->width > 16384 || self->height <= 0 || self->height > 16384 ||
      self->radius <= 0 || self->radius > MIN (self->width, self->height) / 2 ||
      self->x < self->radius || self->x > self->width - self->radius ||
      self->y < self->radius || self->y > self->height - self->radius)
    return NULL;
  return GTK_WIDGET (g_steal_pointer (&self));
}
