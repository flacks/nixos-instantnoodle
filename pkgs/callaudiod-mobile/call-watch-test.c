/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "call-watch.h"

#define SERVICE "org.freedesktop.ModemManager1"
#define ROOT "/org/freedesktop/ModemManager1"
#define CALL "org.freedesktop.ModemManager1.Call"
#define VOICE SERVICE ".Modem.Voice"
#define MODEM ROOT "/Modem/0"
#define FIRST ROOT "/Call/1"
#define SECOND ROOT "/Call/2"

static const char xml[] =
    "<node><interface name='org.freedesktop.DBus.ObjectManager'>"
    "<method name='GetManagedObjects'><arg direction='out' type='a{oa{sa{sv}}}'/>"
    "</method></interface><interface name='org.freedesktop.ModemManager1.Call'>"
    "<property name='State' type='i' access='read'/>"
    "<property name='Multiparty' type='b' access='read'/></interface>"
    "<interface name='org.freedesktop.ModemManager1.Modem.Voice'>"
    "<property name='Calls' type='ao' access='read'/></interface></node>";
static gint state = 2;
static guint changes;
static gboolean second_listed;
static gboolean first_listed = TRUE;

static GVariant *call_paths(void)
{
    const char *paths[2];
    guint n = 0;
    if (first_listed)
        paths[n++] = FIRST;
    if (second_listed)
        paths[n++] = SECOND;
    return g_variant_new_objv(paths, n);
}

static GVariant *properties(gint value)
{
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "State", g_variant_new_int32(value));
    return g_variant_builder_end(&props);
}
static GVariant *voice_properties(void)
{
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "Calls", call_paths());
    return g_variant_builder_end(&props);
}
static GVariant *interfaces(void)
{
    GVariantBuilder iface;
    g_variant_builder_init(&iface, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_builder_add(&iface, "{s@a{sv}}", VOICE, voice_properties());
    return g_variant_builder_end(&iface);
}
static void notify_calls(GDBusConnection *server)
{
    g_dbus_connection_emit_signal(
        server, NULL, MODEM, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        g_variant_new("(s@a{sv}@as)", VOICE, voice_properties(), g_variant_new_strv(NULL, 0)),
        NULL);
}
static void method(GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                   const char *name, GVariant *args, GDBusMethodInvocation *invocation,
                   gpointer data)
{
    GVariantBuilder objects;
    g_assert_cmpstr(name, ==, "GetManagedObjects");
    g_variant_builder_init(&objects, G_VARIANT_TYPE("a{oa{sa{sv}}}"));
    g_variant_builder_add(&objects, "{o@a{sa{sv}}}", MODEM, interfaces());
    g_dbus_method_invocation_return_value(
        invocation, g_variant_new("(@a{oa{sa{sv}}})", g_variant_builder_end(&objects)));
}
static GVariant *get_property(GDBusConnection *bus, const char *sender, const char *path,
                              const char *iface, const char *name, GError **error, gpointer data)
{
    if (g_str_equal(iface, VOICE)) {
        g_assert_cmpstr(name, ==, "Calls");
        return call_paths();
    }
    if (g_str_equal(name, "Multiparty"))
        return g_variant_new_boolean(FALSE);
    g_assert_cmpstr(name, ==, "State");
    return g_variant_new_int32(g_str_equal(path, SECOND) ? 4 : state);
}
static const GDBusInterfaceVTable vtable = {.method_call = method, .get_property = get_property};
static void changed(CadCallWatch *watch, gpointer unused) { changes++; }
static void wait_change(guint previous)
{
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (changes == previous && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_cmpuint(changes, >, previous);
}
static void wait_ready(CadCallWatch *watch)
{
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (!cad_call_watch_is_ready(watch) && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_true(cad_call_watch_is_ready(watch));
}

static void set_group(GDBusConnection *server, const char *path, gboolean joined)
{
    GVariantBuilder props;
    guint before = changes;
    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "Multiparty", g_variant_new_boolean(joined));
    g_dbus_connection_emit_signal(
        server, NULL, path, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        g_variant_new("(s@a{sv}@as)", CALL, g_variant_builder_end(&props),
                      g_variant_new_strv(NULL, 0)), NULL);
    wait_change(before);
}

static void set_state(GDBusConnection *server, gint value)
{
    state = value;
    g_dbus_connection_emit_signal(
        server, NULL, FIRST, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        g_variant_new("(s@a{sv}@as)", CALL, properties(value), g_variant_new_strv(NULL, 0)), NULL);
}
static void name_request(GDBusConnection *bus, gboolean own)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        own ? "RequestName" : "ReleaseName",
        own ? g_variant_new("(su)", SERVICE, 0u) : g_variant_new("(s)", SERVICE),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(reply);
}
static GDBusConnection *connect_bus(void)
{
    g_autoptr(GError) error = NULL;
    GDBusConnection *bus =
        g_dbus_connection_new_for_address_sync(g_getenv("DBUS_SESSION_BUS_ADDRESS"),
                                               G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                                   G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                               NULL, NULL, &error);
    g_assert_no_error(error);
    return bus;
}
int main(void)
{
    g_autoptr(GDBusConnection) server = connect_bus();
    g_autoptr(GDBusConnection) client = connect_bus();
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(xml, NULL);
    guint previous;
    guint64 epoch;
    guint64 serial;
    guint root = g_dbus_connection_register_object(server, ROOT, info->interfaces[0], &vtable, NULL,
                                                   NULL, NULL);
    guint call = g_dbus_connection_register_object(server, FIRST, info->interfaces[1], &vtable,
                                                   NULL, NULL, NULL);
    guint voice = g_dbus_connection_register_object(server, MODEM, info->interfaces[2], &vtable,
                                                    NULL, NULL, NULL);
    guint second = g_dbus_connection_register_object(server, SECOND, info->interfaces[1], &vtable,
                                                     NULL, NULL, NULL);
    g_assert_cmpuint(root, >, 0);
    g_assert_cmpuint(call, >, 0);
    name_request(server, TRUE);
    g_autoptr(CadCallWatch) watch = cad_call_watch_new(client);
    g_signal_connect(watch, "changed", G_CALLBACK(changed), NULL);
    wait_change(0);
    wait_ready(watch);
    g_assert_null(cad_call_watch_get_path(watch)); /* Ringing is not PCM authority. */
    g_assert_cmpstr(cad_call_watch_get_live_path(watch), ==, FIRST);
    serial = cad_call_watch_get_call_serial(watch, FIRST);
    g_assert_cmpuint(serial, >, 0);
    g_assert_cmpstr(cad_call_watch_get_owner(watch), ==, g_dbus_connection_get_unique_name(server));
    previous = changes;
    set_state(server, 4);
    wait_change(previous);
    g_assert_cmpstr(cad_call_watch_get_path(watch), ==, FIRST);
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), ==, serial);
    epoch = cad_call_watch_get_epoch(watch);
    /* Two active calls are ambiguous; do not silently change or mix owners. */
    previous = changes;
    second_listed = TRUE;
    notify_calls(server);
    wait_change(previous);
    g_assert_null(cad_call_watch_get_path(watch));
    wait_ready(watch);
    g_assert_null(cad_call_watch_get_path(watch));
    g_assert_null(cad_call_watch_get_live_path(watch));
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), ==, serial);
    g_assert_cmpuint(cad_call_watch_get_epoch(watch), >, epoch);
    /* A partial merge is still ambiguous. Both legs must agree. */
    set_group(server, FIRST, TRUE);
    g_assert_null(cad_call_watch_get_path(watch));
    set_group(server, SECOND, TRUE);
    g_assert_cmpstr(cad_call_watch_get_path(watch), ==, FIRST);
    g_assert_null(cad_call_watch_get_live_path(watch));
    set_group(server, SECOND, FALSE);
    g_assert_null(cad_call_watch_get_path(watch));
    set_group(server, FIRST, FALSE);
    g_assert_null(cad_call_watch_get_path(watch));
    previous = changes;
    second_listed = FALSE;
    notify_calls(server);
    wait_change(previous);
    g_assert_cmpstr(cad_call_watch_get_path(watch), ==, FIRST);
    epoch = cad_call_watch_get_epoch(watch);
    previous = changes;
    set_state(server, 5); /* Holding does not forget this call's mute intent. */
    wait_change(previous);
    g_assert_cmpstr(cad_call_watch_get_path(watch), ==, FIRST);
    g_assert_cmpstr(cad_call_watch_get_live_path(watch), ==, FIRST);
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), ==, serial);
    g_assert_cmpuint(cad_call_watch_get_epoch(watch), ==, epoch);
    previous = changes;
    set_state(server, 4);
    wait_change(previous);
    g_assert_cmpstr(cad_call_watch_get_path(watch), ==, FIRST);
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), ==, serial);
    g_assert_cmpuint(cad_call_watch_get_epoch(watch), ==, epoch);
    previous = changes;
    set_state(server, 5);
    wait_change(previous);
    g_assert_cmpstr(cad_call_watch_get_path(watch), ==, FIRST);
    g_assert_cmpuint(cad_call_watch_get_epoch(watch), ==, epoch);
    /* A waiting call was answered. Select the connected party regardless
     * of hash order, then return to the first call when the second ends. */
    previous = changes;
    second_listed = TRUE;
    notify_calls(server);
    wait_change(previous);
    wait_ready(watch);
    g_assert_cmpstr(cad_call_watch_get_path(watch), ==, SECOND);
    g_assert_null(cad_call_watch_get_live_path(watch));
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), ==, serial);
    previous = changes;
    second_listed = FALSE;
    notify_calls(server);
    wait_change(previous);
    g_assert_cmpstr(cad_call_watch_get_path(watch), ==, FIRST);
    previous = changes;
    first_listed = FALSE;
    notify_calls(server);
    wait_change(previous);
    g_assert_null(cad_call_watch_get_live_path(watch));
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), ==, 0);
    previous = changes;
    first_listed = TRUE;
    state = 2;
    notify_calls(server);
    wait_change(previous);
    wait_ready(watch);
    g_assert_cmpstr(cad_call_watch_get_live_path(watch), ==, FIRST);
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), >, serial);
    serial = cad_call_watch_get_call_serial(watch, FIRST);
    previous = changes;
    set_state(server, 7);
    wait_change(previous);
    g_assert_null(cad_call_watch_get_path(watch));
    g_assert_null(cad_call_watch_get_live_path(watch));
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), ==, 0);
    previous = changes;
    name_request(server, FALSE);
    wait_change(previous);
    g_assert_null(cad_call_watch_get_owner(watch));
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), ==, 0);
    /* A new owner reusing the same object path must create a new epoch. */
    state = 4;
    epoch = cad_call_watch_get_epoch(watch);
    previous = changes;
    g_autoptr(GDBusConnection) replacement = connect_bus();
    guint next_root = g_dbus_connection_register_object(replacement, ROOT, info->interfaces[0],
                                                        &vtable, NULL, NULL, NULL);
    guint next_call = g_dbus_connection_register_object(replacement, FIRST, info->interfaces[1],
                                                        &vtable, NULL, NULL, NULL);
    guint next_voice = g_dbus_connection_register_object(replacement, MODEM, info->interfaces[2],
                                                         &vtable, NULL, NULL, NULL);
    name_request(replacement, TRUE);
    wait_change(previous);
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (!cad_call_watch_get_path(watch) && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_cmpstr(cad_call_watch_get_path(watch), ==, FIRST);
    g_assert_cmpstr(cad_call_watch_get_owner(watch), ==,
                    g_dbus_connection_get_unique_name(replacement));
    g_assert_cmpuint(cad_call_watch_get_epoch(watch), >, epoch);
    g_assert_cmpuint(cad_call_watch_get_call_serial(watch, FIRST), >, serial);
    g_clear_object(&watch);
    g_dbus_connection_unregister_object(replacement, next_voice);
    g_dbus_connection_unregister_object(replacement, next_call);
    g_dbus_connection_unregister_object(replacement, next_root);
    g_dbus_connection_unregister_object(server, second);
    g_dbus_connection_unregister_object(server, voice);
    g_dbus_connection_unregister_object(server, call);
    g_dbus_connection_unregister_object(server, root);
    g_print("Call watcher follows real D-Bus activation, ambiguity, hangup and owner loss.\n");
    return 0;
}
