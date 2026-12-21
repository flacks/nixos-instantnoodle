/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "call-watch.h"

#define SERVICE "org.freedesktop.ModemManager1"
#define ROOT "/org/freedesktop/ModemManager1"
#define CALL "org.freedesktop.ModemManager1.Call"
#define VOICE "org.freedesktop.ModemManager1.Modem.Voice"
#define ACTIVE 4 /* MMCallState, ModemManager public D-Bus API. */
#define HELD 5
#define TERMINATED 7

struct _CadCallWatch {
    GObject parent_instance;
    GDBusObjectManager *manager;
    char *owner;
    char *path;
    char *live_path;
    guint64 epoch;
    guint64 query;
    GHashTable *calls;
    gboolean ready;
};
G_DEFINE_TYPE(CadCallWatch, cad_call_watch, G_TYPE_OBJECT)
static guint changed_signal;

static gboolean call_path(const char *path)
{
    const char *suffix;
    if (!g_str_has_prefix(path, ROOT "/Call/"))
        return FALSE;
    suffix = path + strlen(ROOT "/Call/");
    if (!*suffix)
        return FALSE;
    for (; *suffix; suffix++)
        if (!g_ascii_isdigit(*suffix))
            return FALSE;
    return TRUE;
}

typedef struct {
    GDBusProxy *proxy;
    char *modem;
    GCancellable *cancel;
    guint64 serial;
} CallEntry;

typedef struct {
    GWeakRef watch;
    char *path;
    guint64 serial;
} CallQuery;

static void free_call(gpointer data)
{
    CallEntry *entry = data;
    g_cancellable_cancel(entry->cancel);
    g_clear_object(&entry->cancel);
    g_clear_object(&entry->proxy);
    g_free(entry->modem);
    g_free(entry);
}

static void select_call(CadCallWatch *self, gboolean owner_changed)
{
    GHashTableIter iterator;
    gpointer key, value;
    const char *selected = NULL;
    const char *live_path = NULL;
    const char *held_path = NULL;
    const char *modem = NULL;
    gboolean conference = TRUE;
    guint held = 0;
    guint active = 0;
    guint live = 0;
    gboolean unresolved = FALSE;
    gboolean ready;

    g_hash_table_iter_init(&iterator, self->calls);
    while (g_hash_table_iter_next(&iterator, &key, &value)) {
        CallEntry *entry = value;
        g_autoptr(GVariant) state =
            entry->proxy ? g_dbus_proxy_get_cached_property(entry->proxy, "State") : NULL;
        if (!state || !g_variant_is_of_type(state, G_VARIANT_TYPE_INT32) ||
            g_variant_get_int32(state) != TERMINATED) {
            live++;
            live_path = key;
        }
        if (!state || !g_variant_is_of_type(state, G_VARIANT_TYPE_INT32)) {
            unresolved = TRUE;
        } else if (g_variant_get_int32(state) == ACTIVE) {
            g_autoptr(GVariant) group =
                g_dbus_proxy_get_cached_property(entry->proxy, "Multiparty");
            if (!group || !g_variant_is_of_type(group, G_VARIANT_TYPE_BOOLEAN) ||
                !g_variant_get_boolean(group) || !entry->modem ||
                (modem && g_strcmp0(modem, entry->modem)))
                conference = FALSE;
            modem = entry->modem;
            active++;
            /* Keep the current route through a merge. If the previous
             * member left, choose a stable survivor regardless of hash order. */
            if (!selected || !g_strcmp0(key, self->path) ||
                (g_strcmp0(selected, self->path) && g_strcmp0(key, selected) < 0))
                selected = key;
        } else if (g_variant_get_int32(state) == HELD) {
            held++;
            held_path = key;
        }
    }
    ready = self->owner && !unresolved;
    /* A held call retains its lease only in the absence of a conversation.
     * Only confirmed members of one modem conference may share a route. */
    if (!active && held == 1)
        selected = held_path;
    if (!ready || (active > 1 && !conference) || held > 1)
        selected = NULL;
    if (!self->owner || live != 1)
        live_path = NULL;
    if (owner_changed || ready != self->ready || g_strcmp0(selected, self->path) ||
        g_strcmp0(live_path, self->live_path)) {
        self->ready = ready;
        g_free(self->path);
        self->path = g_strdup(selected);
        g_free(self->live_path);
        self->live_path = g_strdup(live_path);
        self->epoch++;
        g_signal_emit(self, changed_signal, 0);
    }
}

static void call_properties_changed(GDBusProxy *proxy, GVariant *changed,
                                    const char *const *invalidated, gpointer data)
{
    CadCallWatch *self = data;
    CallEntry *entry = g_hash_table_lookup(self->calls, g_dbus_proxy_get_object_path(proxy));
    if (entry && entry->proxy == proxy) {
        guint64 epoch = self->epoch;
        select_call(self, FALSE);
        /* Notify state changes without replacing an unchanged call identity. */
        if (self->epoch == epoch)
            g_signal_emit(self, changed_signal, 0);
    }
}

static void call_ready(GObject *object, GAsyncResult *reply, gpointer data)
{
    CallQuery *query = data;
    g_autoptr(CadCallWatch) self = g_weak_ref_get(&query->watch);
    g_autoptr(GDBusProxy) proxy = g_dbus_proxy_new_finish(reply, NULL);
    CallEntry *entry = self ? g_hash_table_lookup(self->calls, query->path) : NULL;
    if (entry && entry->serial == query->serial && proxy) {
        entry->proxy = g_steal_pointer(&proxy);
        g_signal_connect_object(entry->proxy, "g-properties-changed",
                                G_CALLBACK(call_properties_changed), self, 0);
        select_call(self, FALSE);
    }
    g_weak_ref_clear(&query->watch);
    g_free(query->path);
    g_free(query);
}

static void refresh(CadCallWatch *self)
{
    g_autofree char *owner =
        g_dbus_object_manager_client_get_name_owner(G_DBUS_OBJECT_MANAGER_CLIENT(self->manager));
    g_autoptr(GHashTable) wanted = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    GList *objects = g_dbus_object_manager_get_objects(self->manager);
    gboolean owner_changed = g_strcmp0(owner, self->owner) != 0;
    GHashTableIter iterator;
    gpointer key, value;

    if (owner_changed) {
        g_hash_table_remove_all(self->calls);
        g_free(self->owner);
        self->owner = g_steal_pointer(&owner);
    }
    /* Calls are exported independently, outside ObjectManager. Voice.Calls on
     * managed modems is the authoritative list; proxy each through this unique
     * owner so an old response cannot bind a replacement ModemManager process.
     */
    for (GList *node = objects; self->owner && node; node = node->next) {
        g_autoptr(GDBusInterface) iface = g_dbus_object_get_interface(node->data, VOICE);
        g_autoptr(GVariant) paths = NULL;
        GVariantIter paths_iterator;
        const char *path;
        if (!G_IS_DBUS_PROXY(iface))
            continue;
        paths = g_dbus_proxy_get_cached_property(G_DBUS_PROXY(iface), "Calls");
        if (!paths || !g_variant_is_of_type(paths, G_VARIANT_TYPE("ao")))
            continue;
        g_variant_iter_init(&paths_iterator, paths);
        while (g_variant_iter_next(&paths_iterator, "&o", &path))
            if (call_path(path))
                g_hash_table_replace(wanted, g_strdup(path),
                                     g_strdup(g_dbus_object_get_object_path(node->data)));
    }
    g_list_free_full(objects, g_object_unref);
    g_hash_table_iter_init(&iterator, self->calls);
    while (g_hash_table_iter_next(&iterator, &key, &value))
        if (g_strcmp0(((CallEntry *)value)->modem, g_hash_table_lookup(wanted, key)))
            g_hash_table_iter_remove(&iterator);
    g_hash_table_iter_init(&iterator, wanted);
    while (g_hash_table_iter_next(&iterator, &key, NULL)) {
        CallEntry *entry;
        CallQuery *query;
        if (g_hash_table_contains(self->calls, key))
            continue;
        entry = g_new0(CallEntry, 1);
        entry->cancel = g_cancellable_new();
        entry->modem = g_strdup(g_hash_table_lookup(wanted, key));
        entry->serial = ++self->query;
        g_hash_table_insert(self->calls, g_strdup(key), entry);
        query = g_new0(CallQuery, 1);
        g_weak_ref_init(&query->watch, self);
        query->path = g_strdup(key);
        query->serial = entry->serial;
        g_dbus_proxy_new(g_dbus_object_manager_client_get_connection(
                             G_DBUS_OBJECT_MANAGER_CLIENT(self->manager)),
                         G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, self->owner, key, CALL,
                         entry->cancel, call_ready, query);
    }
    select_call(self, owner_changed);
}

static void object_changed(GDBusObjectManager *manager, GDBusObject *object, gpointer data)
{
    refresh(data);
}
static void interface_changed(GDBusObjectManager *manager, GDBusObject *object,
                              GDBusInterface *interface, gpointer data)
{
    refresh(data);
}
static void properties_changed(GDBusObjectManagerClient *manager, GDBusObjectProxy *object,
                               GDBusProxy *proxy, GVariant *changed, const char *const *invalidated,
                               gpointer data)
{
    if (g_str_equal(g_dbus_proxy_get_interface_name(proxy), VOICE))
        refresh(data);
}
static void owner_changed(GObject *manager, GParamSpec *property, gpointer data) { refresh(data); }
static void manager_ready(GObject *object, GAsyncResult *reply, gpointer data)
{
    g_autoptr(CadCallWatch) self = data;
    g_autoptr(GError) error = NULL;
    self->manager = g_dbus_object_manager_client_new_finish(reply, &error);
    if (!self->manager)
        return;
    g_signal_connect_object(self->manager, "object-added", G_CALLBACK(object_changed), self, 0);
    g_signal_connect_object(self->manager, "object-removed", G_CALLBACK(object_changed), self, 0);
    g_signal_connect_object(self->manager, "interface-added", G_CALLBACK(interface_changed), self,
                            0);
    g_signal_connect_object(self->manager, "interface-removed", G_CALLBACK(interface_changed), self,
                            0);
    g_signal_connect_object(self->manager, "interface-proxy-properties-changed",
                            G_CALLBACK(properties_changed), self, 0);
    g_signal_connect_object(self->manager, "notify::name-owner", G_CALLBACK(owner_changed), self,
                            0);
    refresh(self);
}
static void cad_call_watch_dispose(GObject *object)
{
    CadCallWatch *self = CAD_CALL_WATCH(object);
    g_hash_table_remove_all(self->calls);
    g_clear_object(&self->manager);
    G_OBJECT_CLASS(cad_call_watch_parent_class)->dispose(object);
}
static void cad_call_watch_finalize(GObject *object)
{
    CadCallWatch *self = CAD_CALL_WATCH(object);
    g_free(self->owner);
    g_free(self->path);
    g_free(self->live_path);
    g_hash_table_unref(self->calls);
    G_OBJECT_CLASS(cad_call_watch_parent_class)->finalize(object);
}
static void cad_call_watch_class_init(CadCallWatchClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = cad_call_watch_dispose;
    G_OBJECT_CLASS(klass)->finalize = cad_call_watch_finalize;
    changed_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                  NULL, NULL, G_TYPE_NONE, 0);
}
static void cad_call_watch_init(CadCallWatch *self)
{
    self->calls = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_call);
}

CadCallWatch *cad_call_watch_new(GDBusConnection *connection)
{
    CadCallWatch *self = g_object_new(CAD_TYPE_CALL_WATCH, NULL);
    g_dbus_object_manager_client_new(
        connection, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START, SERVICE, ROOT, NULL, NULL,
        NULL, NULL, manager_ready, g_object_ref(self));
    return self;
}
const char *cad_call_watch_get_path(CadCallWatch *self) { return self->path; }
const char *cad_call_watch_get_owner(CadCallWatch *self) { return self->owner; }
const char *cad_call_watch_get_live_path(CadCallWatch *self) { return self->live_path; }

guint64 cad_call_watch_get_call_serial(CadCallWatch *self, const char *path)
{
    CallEntry *entry = path ? g_hash_table_lookup(self->calls, path) : NULL;
    g_autoptr(GVariant) state =
        entry && entry->proxy ? g_dbus_proxy_get_cached_property(entry->proxy, "State") : NULL;
    if (!self->owner || !entry ||
        (state && g_variant_is_of_type(state, G_VARIANT_TYPE_INT32) &&
         g_variant_get_int32(state) == TERMINATED))
        return 0;
    return entry->serial;
}
guint64 cad_call_watch_get_epoch(CadCallWatch *self) { return self->epoch; }

gboolean cad_call_watch_is_ready(CadCallWatch *self) { return self->ready; }
