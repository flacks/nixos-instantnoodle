/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "cui-audio-routes.h"

#define NAME "org.mobian_project.CallAudio"
#define PATH "/org/mobian_project/CallAudio"

static const char xml[]
  = "<node><interface name='" NAME "'>"
    "<property name='AvailableRoutes' type='a(ss)' access='read'/>"
    "<property name='SelectedRoute' type='s' access='read'/>"
    "<property name='MicState' type='u' access='read'/>"
    "<method name='MuteMic'><arg type='b' direction='in'/>"
    "<arg type='b' direction='out'/></method>"
    "<method name='SelectRoute'><arg type='s' direction='in'/>"
    "<arg type='b' direction='out'/></method></interface></node>";

typedef struct {
  GDBusConnection       *bus;
  GDBusMethodInvocation *pending;
  CuiAudioRoutes        *model;
  GVariant              *routes;
  const char            *selected;
  char                  *requested;
  guint                  requests;
  guint                  registration;
  guint                  mic_state;
  gboolean               requested_mute;
} Fixture;

static GVariant *
get_property (GDBusConnection *bus, const char *sender, const char *path,
              const char *interface, const char *property, GError **error,
              gpointer data)
{
  Fixture *f = data;
  if (g_str_equal (property, "AvailableRoutes"))
    return g_variant_ref (f->routes);
  if (g_str_equal (property, "MicState"))
    return g_variant_new_uint32 (f->mic_state);
  return g_variant_new_string (f->selected);
}

static void
method (GDBusConnection *bus, const char *sender, const char *path,
        const char *interface, const char *name, GVariant *params,
        GDBusMethodInvocation *invocation, gpointer data)
{
  Fixture *f = data;
  g_assert_null (f->pending);
  g_free (f->requested);
  f->requested = NULL;
  if (g_str_equal (name, "MuteMic"))
    g_variant_get (params, "(b)", &f->requested_mute);
  else {
    g_assert_cmpstr (name, ==, "SelectRoute");
    g_variant_get (params, "(s)", &f->requested);
  }
  f->pending = g_object_ref (invocation);
  f->requests++;
}

static const GDBusInterfaceVTable vtable = {
  .method_call = method,
  .get_property = get_property,
};

/* Bounded asynchronous waits: no tests depend on ordering a callback against
 * a fixed sleep, and a missing state fails rather than hanging a builder. */
#define WAIT(condition)                                                        \
  G_STMT_START                                                                 \
  {                                                                            \
    gint64 deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;            \
    while (!(condition) && g_get_monotonic_time () < deadline) {               \
      while (g_main_context_iteration (NULL, FALSE))                           \
        ;                                                                      \
      g_usleep (1000);                                                         \
    }                                                                          \
    g_assert_true (condition);                                                 \
  }                                                                            \
  G_STMT_END

static void
name_call (Fixture *f, const char *method_name)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_sync (
    f->bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
    "org.freedesktop.DBus", method_name,
    g_str_equal (method_name, "RequestName") ? g_variant_new ("(su)", NAME, 0u)
                                             : g_variant_new ("(s)", NAME),
    G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (reply);
}

static void
reply (Fixture *f, gboolean success)
{
  g_dbus_method_invocation_return_value (f->pending,
                                         g_variant_new ("(b)", success));
  g_clear_object (&f->pending);
}

static void
publish (Fixture *f, const char *selected, gboolean available)
{
  GVariantBuilder properties, routes;
  f->selected = selected;
  g_clear_pointer (&f->routes, g_variant_unref);
  g_variant_builder_init (&routes, G_VARIANT_TYPE ("a(ss)"));
  if (available) {
    g_variant_builder_add (&routes, "(ss)", "earpiece", "Earpiece");
    g_variant_builder_add (&routes, "(ss)", "speaker", "Speaker");
    g_variant_builder_add (&routes, "(ss)", "bluetooth:42", "Headset");
  }
  f->routes = g_variant_ref_sink (g_variant_builder_end (&routes));
  g_variant_builder_init (&properties, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&properties, "{sv}", "AvailableRoutes", f->routes);
  g_variant_builder_add (&properties, "{sv}", "SelectedRoute",
                         g_variant_new_string (selected));
  g_dbus_connection_emit_signal (
    f->bus, NULL, PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged",
    g_variant_new ("(sa{sv}as)", NAME, &properties, NULL), NULL);
}

static void
publish_mic (Fixture *f, guint state)
{
  GVariantBuilder properties;

  f->mic_state = state;
  g_variant_builder_init (&properties, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&properties, "{sv}", "MicState",
                         g_variant_new_uint32 (state));
  g_dbus_connection_emit_signal (
    f->bus, NULL, PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged",
    g_variant_new ("(sa{sv}as)", NAME, &properties, NULL), NULL);
}

static void
setup (Fixture *f, gconstpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusNodeInfo) info = g_dbus_node_info_new_for_xml (xml, &error);
  g_assert_no_error (error);
  f->bus = g_dbus_connection_new_for_address_sync (
    g_getenv ("DBUS_SESSION_BUS_ADDRESS"),
    G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT
      | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
    NULL, NULL, &error);
  g_assert_no_error (error);
  f->registration = g_dbus_connection_register_object (
    f->bus, PATH, info->interfaces[0], &vtable, f, NULL, &error);
  g_assert_no_error (error);
  f->mic_state = CALL_AUDIO_MIC_ON;
  publish (f, "earpiece", TRUE);
  name_call (f, "RequestName");
  f->model = cui_audio_routes_new ();
  cui_audio_routes_set_active (f->model, TRUE);
  WAIT (cui_audio_routes_get_ready (f->model));
}

static void
teardown (Fixture *f, gconstpointer data)
{
  g_clear_object (&f->model);
  if (f->pending)
    reply (f, FALSE);
  name_call (f, "ReleaseName");
  g_dbus_connection_unregister_object (f->bus, f->registration);
  g_dbus_connection_close_sync (f->bus, NULL, NULL);
  g_clear_object (&f->bus);
  g_clear_pointer (&f->routes, g_variant_unref);
  g_free (f->requested);
  while (g_main_context_iteration (NULL, FALSE))
    ;
}

static void
select_route (Fixture *f, const char *id)
{
  g_action_group_activate_action (cui_audio_routes_get_actions (f->model),
                                  "select", g_variant_new_string (id));
}

static void
assert_selected (Fixture *f, const char *id)
{
  g_autoptr (GVariant) state = g_action_group_get_action_state (
    cui_audio_routes_get_actions (f->model), "select");
  g_assert_cmpstr (g_variant_get_string (state, NULL), ==, id);
  g_assert_cmpstr (cui_audio_routes_get_selected (f->model), ==, id);
}

static void
test_confirmed (Fixture *f, gconstpointer data)
{
  select_route (f, "bluetooth:42");
  WAIT (f->pending != NULL);
  g_assert_cmpstr (f->requested, ==, "bluetooth:42");
  g_assert_true (cui_audio_routes_get_pending (f->model));
  assert_selected (f, "earpiece");
  select_route (f, "speaker");
  g_assert_cmpuint (f->requests, ==, 1);
  reply (f, TRUE);
  WAIT (!cui_audio_routes_get_pending (f->model));
  assert_selected (f, "earpiece");
  publish (f, "bluetooth:42", TRUE);
  WAIT (g_str_equal (cui_audio_routes_get_selected (f->model), "bluetooth:42"));
  assert_selected (f, "bluetooth:42");
}

static void
test_rejection (Fixture *f, gconstpointer data)
{
  select_route (f, "speaker");
  WAIT (f->pending != NULL);
  reply (f, FALSE);
  WAIT (cui_audio_routes_get_failed (f->model));
  assert_selected (f, "earpiece");
  g_assert_true (cui_audio_routes_get_ready (f->model));
  select_route (f, "bluetooth:42");
  WAIT (f->pending != NULL);
  g_assert_false (cui_audio_routes_get_failed (f->model));
}

static void
test_transition (Fixture *f, gconstpointer data)
{
  publish (f, "", FALSE);
  WAIT (!cui_audio_routes_get_ready (f->model));
  g_assert_true (cui_audio_routes_get_managed (f->model));
  assert_selected (f, "");
  select_route (f, "speaker");
  g_assert_cmpuint (f->requests, ==, 0);
  publish (f, "speaker", TRUE);
  WAIT (cui_audio_routes_get_ready (f->model));
  assert_selected (f, "speaker");
}

static void
test_restart (Fixture *f, gconstpointer data)
{
  select_route (f, "bluetooth:42");
  WAIT (f->pending != NULL);
  name_call (f, "ReleaseName");
  WAIT (!cui_audio_routes_get_pending (f->model));
  g_assert_false (cui_audio_routes_get_ready (f->model));
  g_assert_true (cui_audio_routes_get_managed (f->model));
  assert_selected (f, "");
  reply (f, TRUE);
  publish (f, "speaker", TRUE);
  name_call (f, "RequestName");
  WAIT (cui_audio_routes_get_ready (f->model));
  assert_selected (f, "speaker");
  g_assert_cmpuint (f->requests, ==, 1);
}

static void
test_closed (Fixture *f, gconstpointer data)
{
  gpointer weak = f->model;

  select_route (f, "speaker");
  WAIT (f->pending != NULL);
  g_object_add_weak_pointer (G_OBJECT (f->model), &weak);
  g_clear_object (&f->model);
  g_assert_null (weak);
  reply (f, TRUE);
  while (g_main_context_iteration (NULL, FALSE))
    ;
}

static void
barrier_done (GObject *object, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) value = g_dbus_connection_call_finish (
    G_DBUS_CONNECTION (object), result, &error);
  g_assert_no_error (error);
  g_assert_nonnull (value);
  *(gboolean *)data = TRUE;
}

static void
test_call_ended (Fixture *f, gconstpointer data)
{
  g_autoptr (GDBusMethodInvocation) old = NULL;
  g_autoptr (GDBusConnection) client
    = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  gboolean barrier = FALSE;

  select_route (f, "speaker");
  WAIT (f->pending != NULL);
  old = g_steal_pointer (&f->pending);
  cui_audio_routes_set_active (f->model, FALSE);
  g_assert_false (cui_audio_routes_get_ready (f->model));
  g_assert_false (cui_audio_routes_get_managed (f->model));
  cui_audio_routes_set_active (f->model, TRUE);
  select_route (f, "bluetooth:42");
  WAIT (f->pending != NULL);
  g_dbus_method_invocation_return_value (old, g_variant_new ("(b)", FALSE));
  /* Same server and receiving client connections: the Ping reply follows the
   * old SelectRoute reply, so this assertion cannot race ahead of delivery. */
  g_dbus_connection_call (client, g_dbus_connection_get_unique_name (f->bus),
                          PATH, "org.freedesktop.DBus.Peer", "Ping", NULL,
                          G_VARIANT_TYPE_UNIT, G_DBUS_CALL_FLAGS_NONE, 5000,
                          NULL, barrier_done, &barrier);
  WAIT (barrier);
  g_assert_true (cui_audio_routes_get_pending (f->model));
  g_assert_false (cui_audio_routes_get_failed (f->model));
  reply (f, TRUE);
  WAIT (!cui_audio_routes_get_pending (f->model));
}

static void
test_invalid_target (Fixture *f, gconstpointer data)
{
  select_route (f, "bluetooth:old-card");
  select_route (f, "earpiece");
  g_assert_cmpuint (f->requests, ==, 0);
  g_action_group_change_action_state (cui_audio_routes_get_actions (f->model),
                                      "select",
                                      g_variant_new_string ("speaker"));
  assert_selected (f, "earpiece");
  WAIT (f->pending != NULL);
}

static void
test_legacy (Fixture *f, gconstpointer data)
{
  cui_audio_routes_set_active (f->model, FALSE);
  publish (f, "", FALSE);
  WAIT (!*cui_audio_routes_get_selected (f->model));
  cui_audio_routes_set_active (f->model, TRUE);
  g_assert_false (cui_audio_routes_get_managed (f->model));
  g_assert_false (cui_audio_routes_get_ready (f->model));
}

static void
test_microphone (Fixture *f, gconstpointer data)
{
  g_assert_true (cui_audio_routes_get_mic_ready (f->model));
  cui_audio_routes_mute (f->model, TRUE);
  WAIT (f->pending != NULL);
  g_assert_true (f->requested_mute);
  g_assert_false (cui_audio_routes_get_mic_ready (f->model));
  g_assert_cmpint (cui_audio_routes_get_mic_state (f->model), ==, CALL_AUDIO_MIC_ON);
  reply (f, TRUE);
  WAIT (!cui_audio_routes_get_mic_pending (f->model));
  g_assert_cmpint (cui_audio_routes_get_mic_state (f->model), ==, CALL_AUDIO_MIC_ON);
  publish_mic (f, CALL_AUDIO_MIC_OFF);
  WAIT (cui_audio_routes_get_mic_state (f->model) == CALL_AUDIO_MIC_OFF);
  /* Another call view or Sound settings can change the same property. */
  publish_mic (f, CALL_AUDIO_MIC_ON);
  WAIT (cui_audio_routes_get_mic_state (f->model) == CALL_AUDIO_MIC_ON);
  g_assert_cmpuint (f->requests, ==, 1);
}

static void
test_microphone_failure (Fixture *f, gconstpointer data)
{
  cui_audio_routes_mute (f->model, TRUE);
  WAIT (f->pending != NULL);
  reply (f, FALSE);
  WAIT (cui_audio_routes_get_mic_failed (f->model));
  g_assert_cmpint (cui_audio_routes_get_mic_state (f->model), ==, CALL_AUDIO_MIC_ON);
  publish_mic (f, 42);
  WAIT (!cui_audio_routes_get_mic_ready (f->model));
  g_assert_cmpint (cui_audio_routes_get_mic_state (f->model), ==, CALL_AUDIO_MIC_UNKNOWN);
  cui_audio_routes_mute (f->model, TRUE);
  g_assert_cmpuint (f->requests, ==, 1);
  name_call (f, "ReleaseName");
  WAIT (!cui_audio_routes_get_ready (f->model));
  g_assert_false (cui_audio_routes_get_mic_ready (f->model));
}

static void
test_microphone_call_replaced (Fixture *f, gconstpointer data)
{
  g_autoptr (GDBusMethodInvocation) old = NULL;
  g_autoptr (GDBusConnection) client = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  gboolean barrier = FALSE;

  cui_audio_routes_mute (f->model, TRUE);
  WAIT (f->pending != NULL);
  old = g_steal_pointer (&f->pending);
  cui_audio_routes_set_active (f->model, FALSE);
  g_assert_cmpint (cui_audio_routes_get_mic_state (f->model), ==, CALL_AUDIO_MIC_UNKNOWN);
  cui_audio_routes_set_active (f->model, TRUE);
  cui_audio_routes_mute (f->model, TRUE);
  WAIT (f->pending != NULL);
  g_dbus_method_invocation_return_value (old, g_variant_new ("(b)", FALSE));
  g_dbus_connection_call (client, g_dbus_connection_get_unique_name (f->bus),
                          PATH, "org.freedesktop.DBus.Peer", "Ping", NULL,
                          G_VARIANT_TYPE_UNIT, G_DBUS_CALL_FLAGS_NONE, 5000,
                          NULL, barrier_done, &barrier);
  WAIT (barrier);
  g_assert_true (cui_audio_routes_get_mic_pending (f->model));
  g_assert_false (cui_audio_routes_get_mic_failed (f->model));
  reply (f, TRUE);
  WAIT (!cui_audio_routes_get_mic_pending (f->model));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
#define TEST(name)                                                             \
  g_test_add ("/routes/" #name, Fixture, NULL, setup, test_##name, teardown)
  TEST (confirmed);
  TEST (rejection);
  TEST (transition);
  TEST (restart);
  TEST (closed);
  TEST (call_ended);
  TEST (invalid_target);
  TEST (legacy);
  TEST (microphone);
  TEST (microphone_failure);
  TEST (microphone_call_replaced);
  return g_test_run ();
}
