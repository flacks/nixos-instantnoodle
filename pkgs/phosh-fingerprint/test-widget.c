/* SPDX-License-Identifier: GPL-3.0-or-later */
#define FINGERPRINT_HELPER "/proc/self/exe"
#include "fingerprint.c"
#include <unistd.h>
#include <string.h>
#include <handy.h>

static guint accepted, rejected;
static guint scan_started, scan_stopped;

static void
scan_active_changed (PhoshFingerprint *self)
{
  gboolean active;

  g_object_get (self, "scan-active", &active, NULL);
  if (active)
    scan_started++;
  else
    scan_stopped++;
}

static void
assert_scan_active (PhoshFingerprint *self, gboolean expected)
{
  gboolean active;

  g_object_get (self, "scan-active", &active, NULL);
  g_assert_cmpint (active, ==, expected);
}

static void
save_preview (GtkWidget *widget, const char *name)
{
  const char *directory = g_getenv ("PHOSH_FINGERPRINT_TEST_PREVIEW");
  g_autofree char *path = NULL;
  cairo_surface_t *surface;
  cairo_t *cr;

  if (!directory)
    return;
  path = g_build_filename (directory, name, NULL);
  surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32,
                                        2 * gtk_widget_get_allocated_width (widget),
                                        2 * gtk_widget_get_allocated_height (widget));
  cr = cairo_create (surface);
  cairo_scale (cr, 2, 2);
  cairo_set_source_rgb (cr, 0.05, 0.05, 0.05);
  cairo_paint (cr);
  gtk_widget_draw (widget, cr);
  g_assert_cmpint (cairo_surface_write_to_png (surface, path), ==, CAIRO_STATUS_SUCCESS);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

static gboolean
has_label (GtkWidget *widget, const char *text)
{
  gboolean found = FALSE;

  if (GTK_IS_LABEL (widget))
    return g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text) == 0;
  if (GTK_IS_CONTAINER (widget)) {
    GList *children = gtk_container_get_children (GTK_CONTAINER (widget));
    for (GList *item = children; item && !found; item = item->next)
      found = has_label (item->data, text);
    g_list_free (children);
  }
  return found;
}

static void
on_rejected (void)
{
  rejected++;
}

static void
authenticated (void)
{
  accepted++;
}
static void
spin (guint milliseconds)
{
  gint64 until = g_get_monotonic_time () + milliseconds * 1000;
  do {
    while (g_main_context_iteration (NULL, FALSE));
    g_usleep (1000);
  } while (g_get_monotonic_time () < until);
}
static void
wait_for_scan_end (PhoshFingerprint *self)
{
  gint64 deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;

  while (self->scan_active && g_get_monotonic_time () < deadline)
    spin (5);
  assert_scan_active (self, FALSE);
}

/* Let the parent inspect the widget while the simulated hardware cleanup is pending. */
static void
wait_for_helper_state (const char *path, const char *expected)
{
  gint64 deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;

  do {
    g_autofree char *state = NULL;

    if (g_file_get_contents (path, &state, NULL, NULL) && g_str_equal (state, expected))
      return;
    spin (5);
  } while (g_get_monotonic_time () < deadline);
  g_error ("Timed out waiting for fingerprint test helper state '%s'", expected);
}

static PhoshFingerprint *
window (GtkWidget **toplevel)
{
  PhoshFingerprint *self = new_reader (g_settings_schema_source_get_default ());
  *toplevel = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  gtk_window_set_default_size (GTK_WINDOW (*toplevel), 127, 127);
  GtkWidget *overlay = gtk_overlay_new ();
  gtk_container_add (GTK_CONTAINER (*toplevel), overlay);
  gtk_container_add (GTK_CONTAINER (overlay), gtk_label_new ("Background"));
  phosh_fingerprint_attach_mask (self, GTK_OVERLAY (overlay));
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), GTK_WIDGET (self));
  gtk_widget_set_size_request (GTK_WIDGET (self), 127, 127);
  self->width = 1080; self->height = 2400;
  self->x = 540; self->y = 1910; self->radius = 127;
  self->scale = 2;
  phosh_fingerprint_set_allowed (self, TRUE);
  g_signal_connect (self, "rejected", G_CALLBACK (on_rejected), NULL);
  g_signal_connect (self, "authenticated", G_CALLBACK (authenticated), NULL);
  g_signal_connect (self, "notify::scan-active", G_CALLBACK (scan_active_changed), NULL);
  gtk_widget_show_all (*toplevel);
  spin (100);
  return self;
}
static gboolean
overlay_position (GtkOverlay *overlay, GtkWidget *widget, GtkAllocation *position,
                  gpointer data)
{
  double scale = data ? *(double *) data : 1;
  if (!PHOSH_IS_FINGERPRINT (widget))
    return FALSE;
  return phosh_fingerprint_position (PHOSH_FINGERPRINT (widget),
                                     gtk_widget_get_allocated_width (GTK_WIDGET (overlay)),
                                     gtk_widget_get_allocated_height (GTK_WIDGET (overlay)),
                                     scale, position);
}

static void
overlay_allocated (GtkWidget *top, GtkAllocation *allocation, PhoshFingerprint *self)
{
  GtkAllocation position;
  (void) top;
  phosh_fingerprint_set_allowed (self,
                                 phosh_fingerprint_position (self, allocation->width,
                                                             allocation->height, 1, &position));
}

#include "test-enrollment.c"

static int
bottom_edge (GtkWidget *widget, GtkWidget *overlay)
{
  int x, y;

  g_assert_true (gtk_widget_translate_coordinates (widget, overlay, 0, 0, &x, &y));
  return y + gtk_widget_get_allocated_height (widget);
}

/* The standalone widget test has no PhoshStyleManager. Supply the two
 * palettes used by the shell and exercise a live theme change. */
static void
set_palette (GtkCssProvider *palette, gboolean light)
{
  gtk_css_provider_load_from_data (palette, light ?
    "@define-color phosh_button_bg_color #e0e0e0; @define-color phosh_fg_color black;" :
    "@define-color phosh_button_bg_color #282828; @define-color phosh_fg_color white;",
    -1, NULL);
}

static void
assert_surface (GtkWidget *widget, gboolean light)
{
  int width = gtk_widget_get_allocated_width (widget);
  int height = gtk_widget_get_allocated_height (widget);
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *cr = cairo_create (surface);
  guint32 *pixels;
  int stride;
  gboolean ink = FALSE;

  /* White wallpaper behind the dark controls, black behind the light ones.
   * Check the visible glyphs and their backing, including the clear inset. */
  cairo_set_source_rgb (cr, !light, !light, !light);
  cairo_paint (cr);
  gtk_widget_draw (widget, cr);
  cairo_surface_flush (surface);
  pixels = (guint32 *) cairo_image_surface_get_data (surface);
  stride = cairo_image_surface_get_stride (surface) / sizeof (*pixels);
  if (GTK_IS_BUTTON (widget))
    g_assert_cmphex (pixels[height / 2 * stride + 3], ==, light ? 0xff000000 : 0xffffffff);
  int edge = GTK_IS_BUTTON (widget) ? 12 : 6;
  int backing = pixels[height / 2 * stride + edge] & 0xff;
  g_assert_true (light ? backing > 165 : backing < 95);
  for (int y = height / 4; y < height * 3 / 4 && !ink; y++)
    for (int x = width / 4; x < width * 3 / 4; x++) {
      int value = pixels[y * stride + x] & 0xff;
      if (light ? value < 40 : value > 215) {
        ink = TRUE;
        break;
      }
    }
  g_assert_true (ink);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

static void
test_scaled_layout (GtkCssProvider *palette)
{
  const double scales[] = { 2, 2.5, 3 };

  for (guint i = 0; i < G_N_ELEMENTS (scales); i++) {
    double scale = scales[i];
    int width = lround (1080 / scale), height = lround (2400 / scale);
    GtkWidget *top = gtk_window_new (GTK_WINDOW_TOPLEVEL);
    GtkWidget *overlay = gtk_overlay_new ();
    PhoshFingerprint *self = new_reader (g_settings_schema_source_get_default ());
    GtkAllocation position;
    PangoRectangle ink;
    int x, y, offset_x, offset_y;
    g_autofree char *name = g_strdup_printf ("lockscreen-scale-%.1f.png", scale);

    self->width = 1080; self->height = 2400;
    self->x = 540; self->y = 1910; self->radius = 127;
    g_assert_true (phosh_fingerprint_position (self, width, height, scale, &position));
    gtk_window_set_default_size (GTK_WINDOW (top), width, height);
    gtk_container_add (GTK_CONTAINER (top), overlay);
    g_autoptr (GtkBuilder) ui = gtk_builder_new_from_file ("fingerprint-info.ui");
    GtkWidget *info = GTK_WIDGET (gtk_builder_get_object (ui, "box_info"));
    GtkWidget *hint = GTK_WIDGET (gtk_builder_get_object (ui, "box_unlock_hint"));
    GtkScrolledWindow *sw = GTK_SCROLLED_WINDOW (gtk_builder_get_object (ui, "sw_notifications"));
    GtkAdjustment *scroll = gtk_scrolled_window_get_vadjustment (sw);
    GtkWidget *list = GTK_WIDGET (gtk_builder_get_object (ui, "list_notifications"));
    GtkRevealer *rev = GTK_REVEALER (gtk_builder_get_object (ui, "rev_notifications"));
    GtkWidget *last = NULL;
    GtkRevealer *media = GTK_REVEALER (gtk_builder_get_object (ui, "rev_media_player"));
    GtkRevealer *calls = GTK_REVEALER (gtk_builder_get_object (ui, "rev_call_notifications"));
    GtkWidget *player = GTK_WIDGET (gtk_builder_get_object (ui, "media_player"));
    GtkWidget *call_list = GTK_WIDGET (gtk_builder_get_object (ui, "list_calls"));

    gtk_container_add (GTK_CONTAINER (overlay), info);
    gtk_widget_set_size_request (GTK_WIDGET (gtk_builder_get_object (ui, "lbl_clock")), -1, 96);
    gtk_revealer_set_transition_duration (rev, 0);
    gtk_revealer_set_transition_duration (media, 0);
    gtk_revealer_set_transition_duration (calls, 0);
    gtk_widget_set_size_request (player, -1, 110);
    gtk_container_add (GTK_CONTAINER (call_list), gtk_label_new ("Call"));
    phosh_fingerprint_attach_hint (self, hint);
    phosh_fingerprint_attach_mask (self, GTK_OVERLAY (overlay));
    gtk_overlay_add_overlay (GTK_OVERLAY (overlay), GTK_WIDGET (self));
    g_signal_connect (overlay, "get-child-position", G_CALLBACK (overlay_position), &scale);
    phosh_fingerprint_set_allowed (self, TRUE);
    gtk_widget_show_all (top);
    spin (150);
    g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (self)));
    g_assert_false (gtk_widget_get_visible (self->label));
    /* Start empty, then add enough notifications to require scrolling. */
    for (guint row = 0; row < 16; row++) {
      g_autofree char *text = g_strdup_printf ("Notification %u", row + 1);
      last = gtk_label_new (text);
      gtk_widget_set_size_request (last, -1, 80);
      gtk_container_add (GTK_CONTAINER (list), last);
    }
    gtk_widget_show_all (list);
    gtk_revealer_set_reveal_child (media, TRUE);
    gtk_revealer_set_reveal_child (calls, TRUE);
    gtk_revealer_set_reveal_child (rev, TRUE);
    spin (100);
    int bottom = bottom_edge (GTK_WIDGET (sw), overlay);
    g_assert_cmpint (bottom, <, position.y);
    g_assert_cmpfloat (gtk_adjustment_get_upper (scroll), >, gtk_adjustment_get_page_size (scroll));
    gtk_adjustment_set_value (scroll, gtk_adjustment_get_upper (scroll));
    spin (100);
    g_assert_cmpint (bottom_edge (last, overlay), <=, bottom);
    g_assert_cmpint (bottom_edge (last, overlay), >, bottom - 16);
    save_preview (overlay, name);
    update_feedback (self, TRUE);
    spin (100);
    g_assert_true (gtk_widget_get_mapped (self->label));
    g_assert_true (gtk_widget_translate_coordinates (self->label, overlay, 0, 0, &x, &y));
    g_assert_cmpint (abs (2 * x + gtk_widget_get_allocated_width (self->label) - width), <=, 1);
    assert_surface (GTK_WIDGET (self), FALSE);
    assert_surface (self->label, FALSE);
    g_assert_cmpint (bottom_edge (GTK_WIDGET (sw), overlay), ==, bottom);
    g_assert_cmpint (bottom + 8, <=, y);
    g_assert_cmpint (gtk_widget_get_allocated_width (self->label), <, width - 32);
    g_autofree char *retry = g_strdup_printf ("lockscreen-retry-%.1f.png", scale);
    save_preview (overlay, retry);
    if (i == 0) {
      set_palette (palette, TRUE);
      spin (300);
      assert_surface (GTK_WIDGET (self), TRUE);
      assert_surface (self->label, TRUE);
      save_preview (overlay, "lockscreen-retry-high-contrast.png");
      set_palette (palette, FALSE);
      spin (300);
    }
    gtk_label_get_layout_offsets (GTK_LABEL (self->label), &offset_x, &offset_y);
    pango_layout_get_pixel_extents (gtk_label_get_layout (GTK_LABEL (self->label)), &ink, NULL);
    g_assert_cmpint (offset_x + ink.x, >=, 0);
    g_assert_cmpint (offset_x + ink.x + ink.width, <=, gtk_widget_get_allocated_width (self->label));
    g_assert_cmpint (x + offset_x + ink.x, >=, 16);
    g_assert_cmpint (x + offset_x + ink.x + ink.width, <=, width - 16);
    g_assert_cmpint (y + gtk_widget_get_allocated_height (self->label), <,
                     (self->y - self->radius) / scale);
    g_assert_cmpint (y + offset_y + ink.y + ink.height, <, height);
    g_assert_true (gtk_widget_translate_coordinates (GTK_WIDGET (self), overlay, 0, 0, &x, &y));
    g_assert_cmpfloat (fabs ((x + gtk_widget_get_allocated_width (GTK_WIDGET (self)) / 2.0) * scale - self->x), <=, scale);
    g_assert_cmpfloat (fabs ((y + gtk_widget_get_allocated_height (GTK_WIDGET (self)) / 2.0) * scale - self->y), <=, scale);
    /* Change the same mapped view, not just its initial scale. Overlay children
     * may be allocated before the sensor target updates its cached scale.
     */
    scale = scale == 2.5 ? 3 : 2.5;
    width = lround (1080 / scale); height = lround (2400 / scale);
    gtk_window_resize (GTK_WINDOW (top), width, height);
    spin (150);
    g_assert_true (gtk_widget_translate_coordinates (self->label, overlay, 0, 0, &x, &y));
    g_assert_cmpint (bottom_edge (GTK_WIDGET (sw), overlay) + 8, <=, y);
    g_assert_cmpint (y + gtk_widget_get_allocated_height (self->label), ==,
                     (int) floor ((self->y - self->radius) / scale) - 8);
    g_assert_cmpint (y + gtk_widget_get_allocated_height (self->label), <, height);
    g_signal_emit_by_name (self, "pressed");
    g_assert_false (gtk_widget_get_visible (self->label));
    phosh_fingerprint_cancel (self);
    g_assert_false (gtk_widget_get_visible (self->label));
    self->attempts = 10;
    update_feedback (self, TRUE);
    spin (100);
    g_assert_true (has_label (self->label, "Use PIN"));
    g_assert_true (gtk_widget_translate_coordinates (self->label, overlay, 0, 0, &x, &y));
    int reserved = bottom_edge (GTK_WIDGET (sw), overlay);
    g_assert_cmpint (reserved + 8, <=, y);
    /* A swipe away from the info page cancels input immediately. A cancelled
     * swipe must keep the same viewport through the new enrollment query. */
    phosh_fingerprint_set_paging (self, TRUE);
    phosh_fingerprint_set_allowed (self, FALSE);
    spin (100);
    g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
    g_assert_cmpint (bottom_edge (GTK_WIDGET (sw), overlay), ==, reserved);
    defer_enrollment = TRUE;
    phosh_fingerprint_set_paging (self, FALSE);
    phosh_fingerprint_set_allowed (self, TRUE);
    spin (100);
    g_assert_cmpint (bottom_edge (GTK_WIDGET (sw), overlay), ==, reserved);
    enrolled_count = 0;
    finish_pending_enrollment ();
    spin (100);
    g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
    g_assert_cmpint (bottom_edge (GTK_WIDGET (sw), overlay), >, reserved);
    enrolled_count = 1;
    defer_enrollment = FALSE;
    gtk_widget_destroy (top);
    spin (100);
  }
}

static void
test_overlay_resize (void)
{
  GtkWidget *top = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  GtkWidget *overlay = gtk_overlay_new ();
  PhoshFingerprint *self = new_reader (g_settings_schema_source_get_default ());
  int x, y;

  self->width = 540; self->height = 1200;
  self->x = 270; self->y = 955; self->radius = 63;
  gtk_window_set_default_size (GTK_WINDOW (top), 400, 648);
  gtk_container_add (GTK_CONTAINER (top), overlay);
  GtkWidget *background = gtk_event_box_new ();
  GtkCssProvider *css = gtk_css_provider_new ();
  gtk_css_provider_load_from_data (css, "eventbox { background: #ff0000; }", -1, NULL);
  gtk_style_context_add_provider (gtk_widget_get_style_context (background),
                                  GTK_STYLE_PROVIDER (css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref (css);
  gtk_container_add (GTK_CONTAINER (background), gtk_label_new ("Clock"));
  GtkWidget *carousel = hdy_carousel_new ();
  gtk_container_add (GTK_CONTAINER (carousel), background);
  gtk_container_add (GTK_CONTAINER (overlay), carousel);
  phosh_fingerprint_attach_mask (self, GTK_OVERLAY (overlay));
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), GTK_WIDGET (self));
  g_signal_connect (overlay, "get-child-position", G_CALLBACK (overlay_position), NULL);
  g_signal_connect (top, "size-allocate", G_CALLBACK (overlay_allocated), self);
  gtk_widget_show_all (top);
  spin (100);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
  /* The compositor configures the physical output after the initial allocation.
   * Showing the target inside that allocation used to leave it at 1x1 pixels.
   */
  gtk_window_resize (GTK_WINDOW (top), 540, 1200);
  spin (200);
  g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (self)));
  g_assert_cmpint (gtk_widget_get_allocated_width (GTK_WIDGET (self)), ==, 126);
  g_assert_cmpint (gtk_widget_get_allocated_height (GTK_WIDGET (self)), ==, 126);
  g_assert_true (gtk_widget_translate_coordinates (GTK_WIDGET (self), overlay, 0, 0, &x, &y));
  g_assert_cmpint (x, ==, 207);
  g_assert_cmpint (y, ==, 892);
  g_signal_emit_by_name (self, "pressed");
  spin (75);
  g_assert_null (self->child); /* Cover the background before launching PAM. */
  g_assert_true (self->mask_painted);
  {
    cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 540, 1200);
    cairo_t *cr = cairo_create (surface);
    guint32 *pixels;
    int stride;

    gtk_widget_draw (overlay, cr);
    cairo_surface_flush (surface);
    pixels = (guint32 *) cairo_image_surface_get_data (surface);
    stride = cairo_image_surface_get_stride (surface) / sizeof (*pixels);
    g_assert_cmphex (pixels[8 * stride + 8], ==, 0xff000000);
    g_assert_cmphex (pixels[955 * stride + 270], ==, 0xffffffff);
    cairo_destroy (cr);
    cairo_surface_destroy (surface);
  }
  {
    g_autoptr (GdkPixbuf) visible = gdk_pixbuf_get_from_window (gtk_widget_get_window (top),
                                                               8, 8, 1, 1);
    g_assert_nonnull (visible);
    const guchar *pixel = gdk_pixbuf_get_pixels (visible);
    g_assert_cmpint (pixel[0], ==, 0);
    g_assert_cmpint (pixel[1], ==, 0);
    g_assert_cmpint (pixel[2], ==, 0);
  }
  save_preview (overlay, "oneplus8-fingerprint-mask-ready.png");
  g_signal_emit_by_name (self, "released");
  g_assert_false (gtk_widget_get_visible (self->mask));
  g_signal_handlers_disconnect_by_func (top, G_CALLBACK (overlay_allocated), self);
  phosh_fingerprint_set_allowed (self, FALSE);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
  phosh_fingerprint_set_allowed (self, TRUE);
  phosh_fingerprint_set_allowed (self, FALSE);
  spin (50);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
  phosh_fingerprint_set_allowed (self, TRUE);
  gtk_widget_destroy (top);
  spin (50); /* Destruction also cancels pending visibility work. */
}


int
main (int argc, char **argv)
{
  const char *scenario = g_getenv ("PHOSH_FINGERPRINT_TEST_CHILD");
  g_autofree char *helper_state = NULL;
  GtkWidget *top;
  PhoshFingerprint *self;
  GtkAllocation position;

  if (scenario) {
    if (!strcmp (scenario, "graceful")) {
      const char *state = g_getenv ("PHOSH_FINGERPRINT_TEST_STATE");
      sigset_t signals;
      int received;
      sigemptyset (&signals);
      sigaddset (&signals, SIGINT);
      g_assert_cmpint (sigprocmask (SIG_BLOCK, &signals, NULL), ==, 0);
      g_assert_true (g_file_set_contents (state, "ready", -1, NULL));
      g_assert_cmpint (sigwait (&signals, &received), ==, 0);
      g_assert_cmpint (received, ==, SIGINT);
      g_assert_true (g_file_set_contents (state, "cleaning", -1, NULL));
      wait_for_helper_state (state, "release");
      return 1;
    }
    if (!strcmp (scenario, "slow")) {
      /* Even a successful result arriving after cancellation must be ignored. */
      signal (SIGTERM, SIG_IGN);
      signal (SIGINT, SIG_IGN);
      g_usleep (700000);
    }
    return strcmp (scenario, "reject") == 0 ? 1 : 0;
  }
  start_fingerprint_service ();
  gtk_init (&argc, &argv);
  g_autoptr (GtkCssProvider) palette = gtk_css_provider_new ();
  set_palette (palette, FALSE);
  gtk_style_context_add_provider_for_screen (gdk_screen_get_default (), GTK_STYLE_PROVIDER (palette),
                                             GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_type_ensure (HDY_TYPE_CLAMP);
  g_object_set (gtk_settings_get_default (), "gtk-application-prefer-dark-theme", TRUE, NULL);
  g_assert_true (gtk_icon_theme_has_icon (gtk_icon_theme_get_default (), "auth-fingerprint-symbolic"));
  {
    g_autoptr (GError) icon_error = NULL;
    g_autoptr (GdkPixbuf) icon = gtk_icon_theme_load_icon (gtk_icon_theme_get_default (),
                                                         "auth-fingerprint-symbolic", 40,
                                                         0, &icon_error);
    g_assert_no_error (icon_error);
    g_assert_nonnull (icon);
  }
  g_assert_null (new_reader (NULL));
  test_enrollment_visibility ();
  test_overlay_resize ();
  test_scaled_layout (palette);
  self = window (&top);
  g_assert_false (gtk_widget_get_visible (self->label));
  g_assert_cmpstr (atk_object_get_name (gtk_widget_get_accessible (GTK_WIDGET (self))),
                   ==, "Unlock with fingerprint");
  save_preview (GTK_WIDGET (self), "oneplus8-fingerprint-polish-idle.png");
  g_assert_true (phosh_fingerprint_position (self, 540, 1200, 2, &position));
  g_assert_cmpint (position.x, ==, 206);
  g_assert_cmpint (position.y, ==, 891);
  g_assert_cmpint (position.width, ==, 128);
  g_assert_false (phosh_fingerprint_position (self, 1200, 540, 2, &position));
  g_assert_false (phosh_fingerprint_position (self, 540, 1200, 1, &position));
  g_assert_true (phosh_fingerprint_position (self, 432, 960, 2.5, &position));
  g_assert_cmpint (position.x, ==, 165);
  g_assert_cmpint (position.y, ==, 713);
  g_assert_cmpint (position.width, ==, 102);
  g_assert_true (phosh_fingerprint_position (self, 360, 800, 3, &position));
  g_assert_false (phosh_fingerprint_position (self, 960, 432, 2.5, &position));
  g_assert_true (phosh_fingerprint_position (self, 396, 880, 1080.0 / 396, &position));
  g_assert_true (phosh_fingerprint_position (self, 621, 1380, 1080.0 / 621, &position));
  g_assert_false (phosh_fingerprint_position (self, 432, 960, NAN, &position));
  g_assert_false (phosh_fingerprint_position (self, 432, 960, INFINITY, &position));
  g_assert_false (phosh_fingerprint_position (self, 432, 960, 0, &position));
  g_assert_true (phosh_fingerprint_position (self, 540, 1200, 2, &position));
  g_setenv ("PHOSH_FINGERPRINT_TEST_CHILD", "success", TRUE);
  assert_scan_active (self, FALSE);
  g_signal_emit_by_name (self, "pressed");
  assert_scan_active (self, TRUE);
  g_assert_cmpuint (scan_started, ==, 1);
  wait_for_scan_end (self);
  g_assert_cmpuint (scan_stopped, ==, 1);
  g_assert_cmpuint (accepted, ==, 1);
  g_assert_null (self->child);
  g_signal_emit_by_name (self, "pressed");
  g_assert_false (self->armed); /* Cooldown cannot start another helper. */
  gtk_widget_destroy (top);

  self = window (&top);
  g_signal_emit_by_name (self, "pressed");
  gtk_widget_hide (self->mask);
  spin (250);
  g_assert_null (self->child);
  g_assert_cmpuint (self->attempts, ==, 0);
  g_assert_cmpuint (accepted, ==, 1);
  gtk_widget_destroy (top);

  self = window (&top);
  int state_fd = g_file_open_tmp ("phosh-fingerprint-state-XXXXXX", &helper_state, NULL);
  g_assert_cmpint (state_fd, >=, 0);
  close (state_fd);
  g_setenv ("PHOSH_FINGERPRINT_TEST_STATE", helper_state, TRUE);
  g_setenv ("PHOSH_FINGERPRINT_TEST_CHILD", "graceful", TRUE);
  g_signal_emit_by_name (self, "pressed");
  wait_for_helper_state (helper_state, "ready");
  g_assert_nonnull (self->child);
  phosh_fingerprint_cancel (self);
  assert_scan_active (self, TRUE); /* The top bar must wait for hardware cleanup. */
  guint stopped_before_cleanup = scan_stopped;
  wait_for_helper_state (helper_state, "cleaning");
  g_assert_nonnull (self->child);
  g_assert_true (gtk_widget_get_visible (self->mask));
  g_assert_cmpuint (scan_stopped, ==, stopped_before_cleanup);
  g_assert_true (g_file_set_contents (helper_state, "release", -1, NULL));
  wait_for_scan_end (self);
  g_assert_cmpint (unlink (helper_state), ==, 0);
  g_unsetenv ("PHOSH_FINGERPRINT_TEST_STATE");
  g_assert_cmpuint (scan_stopped, ==, stopped_before_cleanup + 1);
  g_assert_null (self->child);
  g_assert_false (gtk_widget_get_visible (self->mask));
  g_assert_cmpuint (accepted, ==, 1);
  gtk_widget_destroy (top);

  self = window (&top);
  g_setenv ("PHOSH_FINGERPRINT_TEST_CHILD", "slow", TRUE);
  g_signal_emit_by_name (self, "pressed");
  spin (250);
  g_assert_nonnull (self->child);
  g_assert_true (self->mask_painted);
  g_assert_true (gtk_widget_get_visible (self->mask));
  phosh_fingerprint_set_allowed (self, FALSE);
  g_assert_true (gtk_widget_get_visible (self->mask)); /* Cleanup still owns HBM. */
  spin (800);
  g_assert_cmpuint (accepted, ==, 1);
  g_assert_null (self->child);
  g_assert_false (gtk_widget_get_visible (self->mask));
  gtk_widget_destroy (top);

  self = window (&top);
  g_signal_emit_by_name (self, "pressed");
  spin (250);
  gtk_widget_destroy (top);
  spin (800); /* A late completion after destruction cannot emit unlock. */
  g_assert_cmpuint (accepted, ==, 1);

  self = window (&top);
  g_signal_emit_by_name (self, "pressed");
  g_signal_emit_by_name (self, "released");
  spin (250);
  g_assert_null (self->child);
  g_assert_cmpuint (self->attempts, ==, 0);
  g_assert_false (gtk_widget_get_visible (self->mask));
  g_assert_cmpuint (accepted, ==, 1);
  gtk_widget_destroy (top);

  self = window (&top);
  g_setenv ("PHOSH_FINGERPRINT_TEST_CHILD", "reject", TRUE);
  g_signal_emit_by_name (self, "pressed");
  wait_for_scan_end (self);
  g_assert_null (self->child);
  /* Cancellation and success are not rejection feedback. */
  g_assert_cmpuint (rejected, ==, 1);
  g_signal_emit_by_name (self, "released");
  g_assert_true (has_label (self->label, "Try again"));
  g_assert_true (gtk_style_context_has_class (
    gtk_widget_get_style_context (gtk_bin_get_child (GTK_BIN (self))), "retry"));
  save_preview (GTK_WIDGET (self), "oneplus8-fingerprint-polish-retry.png");
  g_signal_emit_by_name (self, "pressed");
  g_assert_false (self->armed);
  spin (500);
  g_signal_emit_by_name (self, "pressed");
  g_assert_true (self->armed); /* A new placement can retry within one second. */
  g_signal_emit_by_name (self, "released");
  g_assert_cmpuint (self->attempts, ==, 1);
  gtk_widget_destroy (top);

  self = window (&top);
  g_setenv ("PHOSH_FINGERPRINT_TEST_CHILD", "reject", TRUE);
  g_object_set (gtk_settings_get_default (), "gtk-enable-animations", FALSE, NULL);
  for (guint i = 0; i < 10; i++) {
    self->retry_after = 0;
    g_signal_emit_by_name (self, "pressed");
    wait_for_scan_end (self);
    g_assert_null (self->child);
  }
  self->retry_after = 0;
  g_signal_emit_by_name (self, "pressed");
  g_assert_false (self->armed);
  g_assert_cmpuint (self->attempts, ==, 10);
  g_assert_cmpuint (rejected, ==, 1 + 10);
  g_assert_false (gtk_style_context_has_class (
    gtk_widget_get_style_context (gtk_bin_get_child (GTK_BIN (self))), "retry"));
  g_assert_true (has_label (self->label, "Use PIN"));
  save_preview (GTK_WIDGET (self), "oneplus8-fingerprint-polish-pin.png");
  g_assert_cmpuint (accepted, ==, 1);
  gtk_widget_destroy (top);
  /* The preference is sampled once per lock. A change while locked must
   * neither refresh the counter nor reopen authentication on this screen. */
  g_autoptr (GSettings) settings = g_settings_new (FINGERPRINT_SCHEMA);
  g_assert_cmpuint (g_settings_get_uint (settings, "max-attempts"), ==, 10);
  g_assert_false (g_settings_get_boolean (settings, "unlimited-attempts"));
  g_assert_true (g_settings_set_uint (settings, "max-attempts", 1));
  self = window (&top);
  g_assert_cmpuint (self->attempt_limit, ==, 1);
  g_signal_emit_by_name (self, "pressed");
  wait_for_scan_end (self);
  g_assert_true (has_label (self->label, "Use PIN"));
  g_assert_true (g_settings_set_boolean (settings, "unlimited-attempts", TRUE));
  self->retry_after = 0;
  g_signal_emit_by_name (self, "pressed");
  g_assert_false (self->armed);
  gtk_widget_destroy (top);

  self = window (&top);
  g_assert_cmpuint (self->attempt_limit, ==, 0);
  guint before = rejected;
  for (guint i = 0; i < 11; i++) {
    self->retry_after = 0;
    g_signal_emit_by_name (self, "pressed");
    wait_for_scan_end (self);
    g_assert_true (has_label (self->label, "Try again"));
    g_assert_false (attempts_exhausted (self));
  }
  g_assert_cmpuint (rejected, ==, before + 11);
  g_assert_cmpuint (accepted, ==, 1);
  g_signal_emit_by_name (self, "pressed");
  g_assert_false (self->armed); /* Even unlimited mode observes the cooldown. */
  gtk_widget_destroy (top);
  g_assert_true (g_settings_set_boolean (settings, "unlimited-attempts", FALSE));
  self = window (&top);
  g_assert_cmpuint (self->attempt_limit, ==, 1);
  gtk_widget_destroy (top);
  g_settings_reset (settings, "max-attempts");
  stop_fingerprint_service ();
  g_print ("Fingerprint widget authentication, geometry and cancellation checks passed\n");
  return 0;
}
