/* SPDX-License-Identifier: GPL-3.0-or-later */
#define TARGET_CONFIG "target.ini"
#include "cc-fingerprint-target.c"

static gboolean allowed = TRUE, completed, prepared;
static GError *prepare_error;
static guint authorizations;
static gboolean hold_authorization;
static GDBusMethodInvocation *held_authorization;

static void
reply_authorization (GDBusMethodInvocation *invocation)
{
  g_dbus_method_invocation_return_value (invocation,
                                         g_variant_new ("((bb@a{ss}))", allowed, !allowed,
                                                        g_variant_new_array (G_VARIANT_TYPE ("{ss}"), NULL, 0)));
}

static void
authorize (GDBusConnection *connection, const char *sender, const char *path, const char *interface, const char *method, GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
  g_autoptr (GVariant) subject = g_variant_get_child_value (parameters, 0);
  g_autoptr (GVariant) kind = g_variant_get_child_value (subject, 0);
  g_autoptr (GVariant) details = g_variant_get_child_value (subject, 1);
  g_autoptr (GVariant) action = g_variant_get_child_value (parameters, 1);
  const char *name;

  g_assert_cmpstr (g_variant_get_string (kind, NULL), ==, "system-bus-name");
  g_assert_true (g_variant_lookup (details, "name", "&s", &name));
  g_assert_cmpstr (name, ==, sender);
  g_assert_cmpstr (g_variant_get_string (action, NULL), ==,
                   "net.reactivated.fprint.device.enroll");
  authorizations++;
  if (hold_authorization)
    held_authorization = g_object_ref (invocation);
  else
    reply_authorization (invocation);
}

static void
cancelled (CcFingerprintTarget *target, guint *count)
{
  (*count)++;
}

static void
ready (GObject *object, GAsyncResult *result, gpointer data)
{
  prepared = cc_fingerprint_target_prepare_finish (CC_FINGERPRINT_TARGET (object),
                                                   result, &prepare_error);
  completed = TRUE;
}

static void
drain (guint milliseconds)
{
  gint64 end = g_get_monotonic_time () + milliseconds * 1000;

  while (g_get_monotonic_time () < end)
    {
      while (g_main_context_iteration (NULL, FALSE))
        ;
      g_usleep (1000);
    }
}

static void
scale_command_done (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  g_assert_true (g_subprocess_wait_check_finish (G_SUBPROCESS (source), result, &error));
  *(gboolean *) data = TRUE;
}

static void
change_scale (double scale)
{
  g_autofree char *value = g_strdup_printf ("%.6f", scale);
  const char *argv[] = { g_getenv ("TEST_RANDR"), "--output", "HEADLESS-1", "--scale", value, NULL };
  g_autoptr (GError) error = NULL;
  g_autoptr (GSubprocess) child = g_subprocess_newv (argv, G_SUBPROCESS_FLAGS_NONE, &error);
  gboolean done = FALSE;

  g_assert_no_error (error);
  g_subprocess_wait_check_async (child, NULL, scale_command_done, &done);
  /* Keep dispatching configure events while the compositor changes scale. */
  for (guint i = 0; i < 500 && !done; i++)
    drain (20);
  g_assert_true (done);
  drain (150);
}

int
main (void)
{
  g_autoptr (GError) error = NULL;
  GdkDisplay *display;
  g_autoptr (GdkMonitor) monitor = NULL;
  GdkRectangle geometry;
  g_autofree char *config = NULL;
  g_autofree char *brightness_file = g_canonicalize_filename ("brightness", NULL);
  GtkWindow *parent;
  CcFingerprintTarget *target;
  g_autoptr (GDBusConnection) bus = NULL;
  g_autoptr (GDBusNodeInfo) node = NULL;
  const GDBusInterfaceVTable vtable = { .method_call = authorize };
  double scale;
  int center_x, center_y;

  gtk_init ();
  display = gdk_display_get_default ();
  monitor = g_list_model_get_item (gdk_display_get_monitors (display), 0);
  gdk_monitor_get_geometry (monitor, &geometry);
  scale = g_ascii_strtod (g_getenv ("TEST_SCALE"), NULL);
  center_x = (int) lround (540 / scale);
  center_y = (int) lround (1910 / scale);
  g_print ("Scale %.3f: logical %dx%d, GTK buffer %d, monitor %.6f\n",
           scale, geometry.width, geometry.height,
           gdk_monitor_get_scale_factor (monitor), gdk_monitor_get_scale (monitor));
  config = g_strdup_printf ("[Sensor]\nName=Test optical reader\nWidth=%d\nHeight=%d\n"
                            "X=%d\nY=%d\nRadius=127\n"
                            "[Illumination]\nBrightnessFile=%s\nBrightnessLevels=0;200;400;\n"
                            "DimAlphas=255;128;64;\n",
                            1080, 2400, 540, 1910, brightness_file);
  g_assert_true (g_file_set_contents (brightness_file, "200\n", -1, &error));
  g_assert_true (g_file_set_contents (TARGET_CONFIG, config, -1, &error));
  parent = GTK_WINDOW (gtk_window_new ());
  gtk_window_set_default_size (parent, 400, 400);
  gtk_window_present (parent);
  for (guint i = 0; i < 100 && !gtk_window_is_active (parent); i++)
    drain (20);
  g_assert_true (gtk_window_is_active (parent));
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  g_assert_no_error (error);
  g_assert_nonnull (target);
  bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  g_assert_no_error (error);
  node = g_dbus_node_info_new_for_xml (
      "<node><interface name='org.freedesktop.PolicyKit1.Authority'>"
      "<method name='CheckAuthorization'><arg type='(sa{sv})' direction='in'/>"
      "<arg type='s' direction='in'/><arg type='a{ss}' direction='in'/>"
      "<arg type='u' direction='in'/><arg type='s' direction='in'/>"
      "<arg type='(bba{ss})' direction='out'/></method></interface></node>",
      &error);
  g_assert_no_error (error);
  g_assert_cmpuint (g_dbus_connection_register_object (bus,
                                                       "/org/freedesktop/PolicyKit1/Authority", node->interfaces[0], &vtable,
                                                       NULL, NULL, &error),
                    >, 0);
  g_bus_own_name_on_connection (bus, "org.freedesktop.PolicyKit1", 0, NULL, NULL, NULL, NULL);
  drain (50);
  cc_fingerprint_target_prepare (target, bus, NULL, ready, NULL);
  for (guint i = 0; i < 100 && !completed; i++)
    drain (20);
  g_assert_true (completed);
  g_assert_no_error (prepare_error);
  g_assert_true (prepared);
  g_assert_cmpuint (authorizations, ==, 1);
  g_assert_true (target->drawn);
  g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (target->window)));
  {
    cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32,
                                                           geometry.width, geometry.height);
    cairo_t *cr = cairo_create (surface);
    guint32 *pixels;

    /* Keep the native UI at one dim level for the whole enrollment session.
     * Contact-driven changes add a second visible transition around each HBM pulse.
     */
    for (guint stage = 0; stage < 4; stage++)
      {
        if (stage == 1)
          target_pressed (NULL, 1, (double) target->x / scale, (double) target->y / scale, target);
        else if (stage == 2)
          target_released (NULL, 1, 0, 0, target);
        else if (stage == 3)
          target_touch_cancelled (NULL, NULL, target);
        cairo_set_operator (cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint (cr);
        cairo_set_operator (cr, CAIRO_OPERATOR_OVER);
        draw_target (GTK_DRAWING_AREA (target->area), cr, geometry.width, geometry.height, target);
        cairo_surface_flush (surface);
        pixels = (guint32 *) cairo_image_surface_get_data (surface);
        g_assert_cmphex (pixels[0], ==, 0x80000000);
        g_assert_cmphex (pixels[center_y * geometry.width + center_x], ==, 0xffffffff);
      }
    /* Feedback stays visible above even a fully opaque compensation mask.
     * The sensor and distant surround must retain exactly their old pixels.
     */
    cc_fingerprint_target_set_feedback (target, "Scan accepted — lift and reposition", TRUE);
    target->surround_alpha = 1.0;
    cairo_set_operator (cr, CAIRO_OPERATOR_SOURCE);
    draw_target (GTK_DRAWING_AREA (target->area), cr, geometry.width, geometry.height, target);
    cairo_surface_flush (surface);
    guint readable = 0;
    int first_pixel = geometry.width, last_pixel = 0;
    for (int y = 0; y < (target->y - target->radius) / scale; y++)
      for (int x = 0; x < geometry.width; x++)
        {
          guint32 pixel = pixels[y * geometry.width + x];
          if (((pixel >> 8) & 255) > 150 && ((pixel >> 8) & 255) > ((pixel >> 16) & 255))
            {
              readable++;
              first_pixel = MIN (first_pixel, x);
              last_pixel = MAX (last_pixel, x);
            }
        }
    g_assert_cmpuint (readable, >, 20);
    g_assert_cmpint (ABS (first_pixel + last_pixel - geometry.width), <, 8);
    g_assert_cmphex (pixels[0], ==, 0xff000000);
    g_assert_cmphex (pixels[center_y * geometry.width + center_x], ==, 0xffffffff);
    target->surround_alpha = 128 / 255.0;
    cairo_set_operator (cr, CAIRO_OPERATOR_OVER);
    /* A later placement must not resample brightness and introduce another step. */
    g_assert_true (g_file_set_contents (brightness_file, "400\n", -1, &error));
    target_pressed (NULL, 1, (double) target->x / scale, (double) target->y / scale, target);
    g_assert_cmpfloat (target->surround_alpha, ==, 128 / 255.0);
    target_released (NULL, 1, 0, 0, target);
    g_assert_true (g_file_set_contents (brightness_file, "200\n", -1, &error));
    cairo_destroy (cr);
    cairo_surface_destroy (surface);
  }
  drain (100);
  {
    g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (GTK_WIDGET (target->window));
    GtkSnapshot *snapshot = gtk_snapshot_new ();
    g_autoptr (GskRenderNode) node = NULL;
    g_autoptr (GdkTexture) texture = NULL;

    gdk_paintable_snapshot (paintable, GDK_SNAPSHOT (snapshot), geometry.width, geometry.height);
    node = gtk_snapshot_free_to_node (snapshot);
    g_assert_nonnull (node);
    texture = gsk_renderer_render_texture (gtk_native_get_renderer (GTK_NATIVE (target->window)),
                                           node, NULL);
    g_assert_nonnull (texture);
    g_assert_true (gdk_texture_save_to_png (texture, "target-mask.png"));
    g_autofree guint8 *rendered = g_malloc0 (geometry.width * geometry.height * 4);
    gdk_texture_download (texture, rendered, geometry.width * 4);
    guint center = (center_y * geometry.width + center_x) * 4;
    for (guint channel = 0; channel < 4; channel++)
      g_assert_cmpuint (rendered[center + channel], ==, 255);
  }
  {
    guint cancellation_count = 0;
    /* Native Settings owns progress and Cancel; the optical overlay only draws. */
    g_assert_true (GTK_IS_DRAWING_AREA (gtk_window_get_child (target->window)));
    g_signal_connect (target, "cancelled", G_CALLBACK (cancelled), &cancellation_count);
    cancel_target (target);
    g_assert_cmpfloat (target->surround_alpha, ==, 128 / 255.0);
    g_assert_cmpuint (cancellation_count, ==, 1);
    g_assert_true (target->stopping);
    g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (target->window)));
    cancel_target (target);
    g_assert_cmpuint (cancellation_count, ==, 1);
    g_signal_handlers_disconnect_by_func (target, G_CALLBACK (cancelled), &cancellation_count);
  }
  cc_fingerprint_target_close (target);
  g_assert_null (target->window);
  g_object_unref (target);

  /* A brightness read failure while mapping cancels before enrollment starts. */
  completed = prepared = FALSE;
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  g_assert_no_error (error);
  g_assert_true (g_file_set_contents (brightness_file, "invalid\n", -1, &error));
  cc_fingerprint_target_prepare (target, bus, NULL, ready, NULL);
  for (guint i = 0; i < 100 && !completed; i++)
    drain (20);
  g_assert_true (completed);
  g_assert_false (prepared);
  g_assert_error (prepare_error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&prepare_error);
  g_assert_null (target->window);
  g_assert_cmpuint (target->ready_timeout, ==, 0);
  g_assert_cmpuint (target->expiry, ==, 0);
  g_object_unref (target);
  g_assert_true (g_file_set_contents (brightness_file, "200\n", -1, &error));

  allowed = FALSE;
  completed = prepared = FALSE;
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  cc_fingerprint_target_prepare (target, bus, NULL, ready, NULL);
  for (guint i = 0; i < 100 && !completed; i++)
    drain (20);
  g_assert_true (completed);
  g_assert_false (prepared);
  g_assert_error (prepare_error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
  g_assert_null (target->window);
  g_clear_error (&prepare_error);
  g_object_unref (target);

  allowed = hold_authorization = TRUE;
  completed = prepared = FALSE;
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  cc_fingerprint_target_prepare (target, bus, NULL, ready, NULL);
  for (guint i = 0; i < 100 && !held_authorization; i++)
    drain (20);
  g_assert_nonnull (held_authorization);
  g_assert_null (target->window);
  cc_fingerprint_target_close (target);
  drain (100);
  g_assert_true (completed);
  g_assert_false (prepared);
  g_assert_error (prepare_error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&prepare_error);
  reply_authorization (held_authorization);
  g_clear_object (&held_authorization);
  drain (100);
  g_assert_null (target->window);
  g_object_unref (target);

  hold_authorization = FALSE;
  completed = prepared = FALSE;
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  cc_fingerprint_target_prepare (target, bus, NULL, ready, NULL);
  for (guint i = 0; i < 100 && !completed; i++)
    drain (20);
  g_assert_true (prepared);
  GtkWindow *other = GTK_WINDOW (gtk_window_new ());
  gtk_window_present (other);
  for (guint i = 0; i < 100 && !gtk_window_is_active (other); i++)
    drain (20);
  g_assert_true (gtk_window_is_active (other));
  drain (50);
  g_assert_null (target->window);
  g_object_unref (target);
  gtk_window_destroy (other);
  gtk_window_present (parent);
  for (guint i = 0; i < 100 && !gtk_window_is_active (parent); i++)
    drain (20);
  hold_authorization = TRUE;
  completed = prepared = FALSE;
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  cc_fingerprint_target_prepare (target, bus, NULL, ready, NULL);
  for (guint i = 0; i < 100 && !held_authorization; i++)
    drain (20);
  other = GTK_WINDOW (gtk_window_new ());
  gtk_window_present (other);
  for (guint i = 0; i < 100 && !gtk_window_is_active (other); i++)
    drain (20);
  reply_authorization (held_authorization);
  g_clear_object (&held_authorization);
  drain (100);
  g_assert_null (target->window);
  cc_fingerprint_target_close (target);
  drain (100);
  g_assert_false (prepared);
  g_clear_error (&prepare_error);
  g_object_unref (target);
  gtk_window_destroy (other);
  gtk_window_present (parent);
  for (guint i = 0; i < 100 && !gtk_window_is_active (parent); i++)
    drain (20);
  hold_authorization = FALSE;
  completed = prepared = FALSE;
  g_bus_own_name_on_connection (bus, "org.gnome.ScreenSaver", 0, NULL, NULL, NULL, NULL);
  drain (50);
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  cc_fingerprint_target_prepare (target, bus, NULL, ready, NULL);
  for (guint i = 0; i < 100 && !completed; i++)
    drain (20);
  g_assert_true (prepared);
  g_assert_true (g_dbus_connection_emit_signal (bus, NULL, "/org/gnome/ScreenSaver",
                                                "org.gnome.ScreenSaver", "ActiveChanged", g_variant_new ("(b)", TRUE), &error));
  drain (100);
  g_assert_null (target->window);
  g_object_unref (target);
  /* A real fractional-scale change cancels an active target before a stale
   * input region can be used; reopening on the new geometry is supported.
   */
  completed = prepared = FALSE;
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  cc_fingerprint_target_prepare (target, bus, NULL, ready, NULL);
  for (guint i = 0; i < 100 && !completed; i++)
    drain (20);
  g_assert_true (prepared);
  change_scale (scale == 2.5 ? 3 : 2.5);
  g_assert_null (target->window);
  g_assert_true (target->closed);
  g_object_unref (target);
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  g_assert_no_error (error);
  g_assert_nonnull (target);
  g_object_unref (target);
  change_scale (scale);
  /* The panel table uses raw DCS brightness, with interpolation and clamping. */
  target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
  g_assert_no_error (error);
  g_assert_nonnull (target);
  {
    double alpha;
    g_assert_true (g_file_set_contents (brightness_file, "100\n", -1, &error));
    g_assert_true (read_surround_alpha (target, &alpha, &error));
    g_assert_cmpfloat_with_epsilon (alpha, 191.5 / 255.0, 0.000001);
    g_assert_true (g_file_set_contents (brightness_file, "600\n", -1, &error));
    g_assert_true (read_surround_alpha (target, &alpha, &error));
    g_assert_cmpfloat (alpha, ==, 64 / 255.0);
    g_assert_true (g_file_set_contents (brightness_file, "invalid\n", -1, &error));
    g_assert_false (read_surround_alpha (target, &alpha, &error));
    g_assert_nonnull (error);
    g_clear_error (&error);
    g_assert_true (g_file_set_contents (brightness_file, "200\n", -1, &error));
  }
  g_object_unref (target);
  {
    g_autoptr (GKeyFile) file = g_key_file_new ();
    g_autofree char *changed = NULL;
    g_assert_true (g_key_file_load_from_data (file, config, -1, G_KEY_FILE_NONE, &error));
    g_key_file_set_string (file, "Illumination", "BrightnessLevels", "0;0;400;");
    changed = g_key_file_to_data (file, NULL, &error);
    g_assert_true (g_file_set_contents (TARGET_CONFIG, changed, -1, &error));
    target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
    g_assert_null (target);
    g_assert_error (error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE);
    g_clear_error (&error);
    g_clear_pointer (&changed, g_free);
    g_key_file_remove_group (file, "Illumination", NULL);
    changed = g_key_file_to_data (file, NULL, &error);
    g_assert_true (g_file_set_contents (TARGET_CONFIG, changed, -1, &error));
    target = cc_fingerprint_target_new (parent, "Test optical reader", &error);
    g_assert_no_error (error);
    g_assert_nonnull (target);
    g_assert_null (target->brightness_file);
    g_object_unref (target);
  }
  gtk_window_destroy (parent);
  g_print ("PASS: authorized optical target is drawn before readiness\n");
  return 0;
}
