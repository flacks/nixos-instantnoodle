/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included by test-widget.c: exercise enrollment through a private D-Bus. */
static GTestDBus *test_bus;
static GDBusConnection *service_bus;
static GDBusMethodInvocation *pending_enrollment;
static guint enrolled_count = 1;
static gboolean reader_missing, enrollment_error, defer_enrollment;
static guint service_objects[2];

static void
fingerprint_method (GDBusConnection *connection, const char *sender,
                    const char *path, const char *interface, const char *method,
                    GVariant *parameters, GDBusMethodInvocation *invocation,
                    gpointer data)
{
  const char *fingers[] = { "left-thumb", "right-thumb", NULL };
  const char *user;

  (void) connection;
  (void) sender;
  (void) path;
  (void) interface;
  (void) data;

  if (g_str_equal (method, "GetDefaultDevice")) {
    if (reader_missing)
      g_dbus_method_invocation_return_dbus_error (invocation,
        "net.reactivated.Fprint.Error.NoSuchDevice", "No reader");
    else
      g_dbus_method_invocation_return_value (invocation,
        g_variant_new ("(o)", "/net/reactivated/Fprint/Device/0"));
    return;
  }
  g_assert_cmpstr (method, ==, "ListEnrolledFingers");
  g_variant_get (parameters, "(&s)", &user);
  g_assert_cmpstr (user, ==, g_get_user_name ());
  if (defer_enrollment) {
    g_assert_null (pending_enrollment);
    pending_enrollment = g_object_ref (invocation);
  } else if (enrollment_error) {
    g_dbus_method_invocation_return_dbus_error (invocation,
      "net.reactivated.Fprint.Error.NoEnrolledPrints", "No prints");
  } else {
    g_dbus_method_invocation_return_value (invocation,
      g_variant_new ("(@as)", g_variant_new_strv (fingers, enrolled_count)));
  }
}

static void
start_fingerprint_service (void)
{
  const char *xml =
    "<node>"
    "<interface name='net.reactivated.Fprint.Manager'>"
    "<method name='GetDefaultDevice'><arg type='o' direction='out'/></method>"
    "</interface>"
    "<interface name='net.reactivated.Fprint.Device'>"
    "<method name='ListEnrolledFingers'><arg type='s' direction='in'/>"
    "<arg type='as' direction='out'/></method>"
    "</interface></node>";
  static const GDBusInterfaceVTable vtable = { .method_call = fingerprint_method };
  g_autoptr (GDBusNodeInfo) info = g_dbus_node_info_new_for_xml (xml, NULL);
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *display = g_strdup (g_getenv ("DISPLAY"));

  test_bus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (test_bus);
  if (display)
    g_setenv ("DISPLAY", display, TRUE);
  g_setenv ("DBUS_SYSTEM_BUS_ADDRESS", g_test_dbus_get_bus_address (test_bus), TRUE);
  service_bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
  g_assert_no_error (error);
  reply = g_dbus_connection_call_sync (service_bus, "org.freedesktop.DBus",
    "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
    g_variant_new ("(su)", "net.reactivated.Fprint", 0), G_VARIANT_TYPE ("(u)"),
    G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &error);
  g_assert_no_error (error);
  service_objects[0] = g_dbus_connection_register_object (service_bus,
    "/net/reactivated/Fprint/Manager", info->interfaces[0], &vtable, NULL, NULL, &error);
  g_assert_no_error (error);
  service_objects[1] = g_dbus_connection_register_object (service_bus,
    "/net/reactivated/Fprint/Device/0", info->interfaces[1], &vtable, NULL, NULL, &error);
  g_assert_no_error (error);
}

static void
finish_pending_enrollment (void)
{
  const char *fingers[] = { enrolled_count ? "left-thumb" : NULL, NULL };

  g_assert_nonnull (pending_enrollment);
  g_dbus_method_invocation_return_value (pending_enrollment,
    g_variant_new ("(^as)", fingers));
  g_clear_object (&pending_enrollment);
  spin (100);
}

static void
test_enrollment_visibility (void)
{
  GtkWidget *top;
  PhoshFingerprint *self;

  enrolled_count = 0;
  self = window (&top);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
  g_signal_emit_by_name (self, "pressed");
  g_assert_false (self->armed);
  g_assert_cmpuint (self->attempts, ==, 0);
  gtk_widget_destroy (top);

  enrollment_error = TRUE;
  self = window (&top);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
  gtk_widget_destroy (top);
  enrollment_error = FALSE;

  reader_missing = TRUE;
  self = window (&top);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
  gtk_widget_destroy (top);
  reader_missing = FALSE;

  enrolled_count = 2;
  self = window (&top);
  g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (self)));
  phosh_fingerprint_set_allowed (self, FALSE);
  enrolled_count = 0;
  phosh_fingerprint_set_allowed (self, TRUE);
  spin (100);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
  phosh_fingerprint_set_allowed (self, FALSE);
  enrolled_count = 1;
  phosh_fingerprint_set_allowed (self, TRUE);
  spin (100);
  g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (self)));
  gtk_widget_destroy (top);

  defer_enrollment = TRUE;
  self = window (&top);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
  phosh_fingerprint_set_allowed (self, FALSE);
  finish_pending_enrollment ();
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (self)));
  gtk_widget_destroy (top);

  self = window (&top);
  gtk_widget_destroy (top);
  finish_pending_enrollment (); /* Late replies must not revive a destroyed view. */
  defer_enrollment = FALSE;
}

static void
stop_fingerprint_service (void)
{
  spin (100);
  for (guint i = 0; i < G_N_ELEMENTS (service_objects); i++)
    g_dbus_connection_unregister_object (service_bus, service_objects[i]);
  g_dbus_connection_close_sync (service_bus, NULL, NULL);
  g_clear_object (&service_bus);
  g_test_dbus_down (test_bus);
  g_clear_object (&test_bus);
}
