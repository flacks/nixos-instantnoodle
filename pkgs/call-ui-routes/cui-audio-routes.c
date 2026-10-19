/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "cui-config.h"
#include "cui-audio-routes.h"
#include <glib/gi18n-lib.h>

#define AUDIO_NAME "org.mobian_project.CallAudio"
#define AUDIO_PATH "/org/mobian_project/CallAudio"
#define AUDIO_IFACE AUDIO_NAME

struct _CuiAudioRoutes {
  GObject             parent_instance;
  guint               watch;
  guint64             epoch;
  guint64             call_epoch;
  GDBusProxy         *proxy;
  GCancellable       *cancel;
  GMenu              *menu;
  GSimpleActionGroup *actions;
  GSimpleAction      *select;
  GVariant           *routes;
  char               *selected;
  char               *label;
  gboolean            active;
  gboolean            managed;
  gboolean            pending;
  gboolean            failed;
  CallAudioMicState    mic_state;
  gboolean            mic_pending;
  gboolean            mic_failed;
};

G_DEFINE_TYPE (CuiAudioRoutes, cui_audio_routes, G_TYPE_OBJECT)

/* Neither connecting nor a pending method keeps a closed call widget alive.
 * Cancellation only drops our interest; the daemon still owns audio cleanup. */
typedef struct {
  GWeakRef self;
  guint64  epoch;
  guint64  call_epoch;
} Request;

static Request *
request_new (CuiAudioRoutes *self)
{
  Request *request = g_new0 (Request, 1);
  g_weak_ref_init (&request->self, self);
  request->epoch = self->epoch;
  request->call_epoch = self->call_epoch;
  return request;
}

static void
request_free (Request *request)
{
  g_weak_ref_clear (&request->self);
  g_free (request);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (Request, request_free)

static const char *
route_label (const char *id, const char *label)
{
  if (g_str_equal (id, "earpiece"))
    return _ ("Earpiece");
  if (g_str_equal (id, "speaker"))
    return _ ("Speaker");
  return label;
}

static gboolean
contains (CuiAudioRoutes *self, const char *id)
{
  GVariantIter iter;
  const char  *key, *label;

  if (!self->routes || !id || !*id)
    return FALSE;
  g_variant_iter_init (&iter, self->routes);
  while (g_variant_iter_next (&iter, "(&s&s)", &key, &label)) {
    if (g_str_equal (key, id))
      return TRUE;
  }
  return FALSE;
}

static void
publish (CuiAudioRoutes *self)
{
  g_simple_action_set_state (self->select,
                             g_variant_new_string (self->selected));
  g_simple_action_set_enabled (self->select, cui_audio_routes_get_ready (self));
  g_signal_emit_by_name (self, "changed");
}

static void
refresh (CuiAudioRoutes *self)
{
  g_autoptr (GVariant) routes = NULL;
  g_autoptr (GVariant) selected = NULL;
  g_autoptr (GVariant) mic = NULL;
  GVariantIter iter;
  const char  *id, *label;

  if (self->proxy) {
    routes = g_dbus_proxy_get_cached_property (self->proxy, "AvailableRoutes");
    selected = g_dbus_proxy_get_cached_property (self->proxy, "SelectedRoute");
    mic = g_dbus_proxy_get_cached_property (self->proxy, "MicState");
  }
  self->mic_state = CALL_AUDIO_MIC_UNKNOWN;
  if (self->active && mic
      && g_variant_is_of_type (mic, G_VARIANT_TYPE_UINT32)) {
    guint state = g_variant_get_uint32 (mic);

    if (state == CALL_AUDIO_MIC_OFF || state == CALL_AUDIO_MIC_ON)
      self->mic_state = state;
  }
  if (!routes || !selected
      || !g_variant_is_of_type (routes, G_VARIANT_TYPE ("a(ss)"))
      || !g_variant_is_of_type (selected, G_VARIANT_TYPE_STRING)) {
    g_clear_pointer (&routes, g_variant_unref);
    g_clear_pointer (&selected, g_variant_unref);
  }

  /* Empty capabilities during a transition or daemon loss must not expose
   * the legacy toggle as an alternative writer during this same call. */
  if (self->active && routes && g_variant_n_children (routes))
    self->managed = TRUE;
  g_clear_pointer (&self->selected, g_free);
  g_clear_pointer (&self->label, g_free);
  self->selected
    = g_strdup (selected ? g_variant_get_string (selected, NULL) : "");
  self->label = g_strdup ("");
  if (!self->routes || !routes || !g_variant_equal (self->routes, routes)) {
    g_menu_remove_all (self->menu);
    if (routes) {
      g_variant_iter_init (&iter, routes);
      while (g_variant_iter_next (&iter, "(&s&s)", &id, &label)) {
        g_autoptr (GMenuItem) item
          = g_menu_item_new (route_label (id, label), NULL);
        g_menu_item_set_action_and_target (item, "call-route.select", "s", id);
        g_menu_append_item (self->menu, item);
      }
    }
    g_clear_pointer (&self->routes, g_variant_unref);
    self->routes = routes ? g_variant_ref (routes) : NULL;
  }
  if (!contains (self, self->selected)) {
    g_clear_pointer (&self->selected, g_free);
    self->selected = g_strdup ("");
  } else {
    g_variant_iter_init (&iter, self->routes);
    while (g_variant_iter_next (&iter, "(&s&s)", &id, &label)) {
      if (g_str_equal (id, self->selected)) {
        g_free (self->label);
        self->label = g_strdup (route_label (id, label));
        break;
      }
    }
  }
  publish (self);
}

static void
selected_cb (GObject *object, GAsyncResult *result, gpointer data)
{
  g_autoptr (Request) request = data;
  g_autoptr (CuiAudioRoutes) self = g_weak_ref_get (&request->self);
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply
    = g_dbus_proxy_call_finish (G_DBUS_PROXY (object), result, &error);
  gboolean success = FALSE;

  if (!self || request->epoch != self->epoch
      || request->call_epoch != self->call_epoch
      || self->proxy != G_DBUS_PROXY (object))
    return;
  if (reply && g_variant_is_of_type (reply, G_VARIANT_TYPE ("(b)")))
    g_variant_get (reply, "(b)", &success);
  self->pending = FALSE;
  self->failed = !success;
  /* A reply never selects a radio item. Only the daemon's property does. */
  refresh (self);
}

static void
select_cb (GSimpleAction *action, GVariant *target, CuiAudioRoutes *self)
{
  const char *id;

  if (!target || !g_variant_is_of_type (target, G_VARIANT_TYPE_STRING)
      || !cui_audio_routes_get_ready (self))
    return;
  id = g_variant_get_string (target, NULL);
  if (!contains (self, id))
    return;
  if (g_str_equal (id, self->selected)) {
    self->failed = FALSE;
    publish (self);
    return;
  }
  self->pending = TRUE;
  self->failed = FALSE;
  publish (self);
  g_dbus_proxy_call (self->proxy, "SelectRoute", g_variant_new ("(s)", id),
                     G_DBUS_CALL_FLAGS_NO_AUTO_START, 60000, self->cancel,
                     selected_cb, request_new (self));
}

static void
properties_changed (GDBusProxy *proxy, GVariant *changed,
                    const char *const *invalidated, CuiAudioRoutes *self)
{
  refresh (self);
}

static void
muted_cb (GObject *object, GAsyncResult *result, gpointer data)
{
  g_autoptr (Request) request = data;
  g_autoptr (CuiAudioRoutes) self = g_weak_ref_get (&request->self);
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply
    = g_dbus_proxy_call_finish (G_DBUS_PROXY (object), result, &error);
  gboolean success = FALSE;

  if (!self || request->epoch != self->epoch
      || request->call_epoch != self->call_epoch
      || self->proxy != G_DBUS_PROXY (object))
    return;
  if (reply && g_variant_is_of_type (reply, G_VARIANT_TYPE ("(b)")))
    g_variant_get (reply, "(b)", &success);
  self->mic_pending = FALSE;
  self->mic_failed = !success;
  /* As with routes, success is not a substitute for the state property. */
  refresh (self);
}

void
cui_audio_routes_mute (CuiAudioRoutes *self, gboolean muted)
{
  if (!cui_audio_routes_get_mic_ready (self)) {
    publish (self);
    return;
  }
  if (muted == (self->mic_state == CALL_AUDIO_MIC_OFF)) {
    self->mic_failed = FALSE;
    publish (self);
    return;
  }
  self->mic_pending = TRUE;
  self->mic_failed = FALSE;
  publish (self);
  g_dbus_proxy_call (self->proxy, "MuteMic", g_variant_new ("(b)", muted),
                     G_DBUS_CALL_FLAGS_NO_AUTO_START, 60000, self->cancel,
                     muted_cb, request_new (self));
}

static void
proxy_ready (GObject *object, GAsyncResult *result, gpointer data)
{
  g_autoptr (Request) request = data;
  g_autoptr (CuiAudioRoutes) self = g_weak_ref_get (&request->self);
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusProxy) proxy = g_dbus_proxy_new_finish (result, &error);

  if (!self || request->epoch != self->epoch || !proxy)
    return;
  self->proxy = g_steal_pointer (&proxy);
  g_signal_connect_object (self->proxy, "g-properties-changed",
                           G_CALLBACK (properties_changed), self, 0);
  refresh (self);
}

static void
clear_connection (CuiAudioRoutes *self)
{
  self->epoch++;
  if (self->cancel)
    g_cancellable_cancel (self->cancel);
  g_clear_object (&self->cancel);
  if (self->proxy)
    g_signal_handlers_disconnect_by_data (self->proxy, self);
  g_clear_object (&self->proxy);
  self->pending = FALSE;
  self->mic_pending = FALSE;
  self->mic_failed = FALSE;
}

static void
appeared (GDBusConnection *connection, const char *name, const char *owner,
          gpointer data)
{
  CuiAudioRoutes *self = data;

  clear_connection (self);
  self->failed = FALSE;
  self->cancel = g_cancellable_new ();
  refresh (self);
  /* Pin the unique owner. Never forward an old menu activation to a restarted
   * daemon with a different PipeWire/card lifetime. */
  g_dbus_proxy_new (connection, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL,
                    owner, AUDIO_PATH, AUDIO_IFACE, self->cancel, proxy_ready,
                    request_new (self));
}

static void
vanished (GDBusConnection *connection, const char *name, gpointer data)
{
  CuiAudioRoutes *self = data;

  clear_connection (self);
  refresh (self);
}

static void
cui_audio_routes_dispose (GObject *object)
{
  CuiAudioRoutes *self = CUI_AUDIO_ROUTES (object);

  if (self->watch) {
    g_bus_unwatch_name (self->watch);
    self->watch = 0;
  }
  clear_connection (self);
  g_clear_object (&self->select);
  g_clear_object (&self->actions);
  g_clear_object (&self->menu);
  g_clear_pointer (&self->routes, g_variant_unref);
  g_clear_pointer (&self->selected, g_free);
  g_clear_pointer (&self->label, g_free);
  G_OBJECT_CLASS (cui_audio_routes_parent_class)->dispose (object);
}

static void
cui_audio_routes_class_init (CuiAudioRoutesClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = cui_audio_routes_dispose;
  g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
cui_audio_routes_init (CuiAudioRoutes *self)
{
  self->selected = g_strdup ("");
  self->label = g_strdup ("");
  self->mic_state = CALL_AUDIO_MIC_UNKNOWN;
  self->menu = g_menu_new ();
  self->actions = g_simple_action_group_new ();
  self->select = g_simple_action_new_stateful ("select", G_VARIANT_TYPE_STRING,
                                               g_variant_new_string (""));
  g_simple_action_set_enabled (self->select, FALSE);
  g_signal_connect_object (self->select, "activate", G_CALLBACK (select_cb),
                           self, 0);
  /* GMenu normally activates actions, but direct change-state requests must
   * take the same confirmed-state path rather than GSimpleAction's default. */
  g_signal_connect_object (self->select, "change-state", G_CALLBACK (select_cb),
                           self, 0);
  g_action_map_add_action (G_ACTION_MAP (self->actions),
                           G_ACTION (self->select));
  self->watch = g_bus_watch_name (G_BUS_TYPE_SESSION, AUDIO_NAME,
                                  G_BUS_NAME_WATCHER_FLAGS_NONE, appeared,
                                  vanished, self, NULL);
}

CuiAudioRoutes *
cui_audio_routes_new (void)
{
  return g_object_new (CUI_TYPE_AUDIO_ROUTES, NULL);
}

void
cui_audio_routes_set_active (CuiAudioRoutes *self, gboolean active)
{
  if (self->active == active)
    return;
  self->active = active;
  if (!active) {
    self->call_epoch++;
    self->pending = FALSE;
    self->managed = FALSE;
    self->failed = FALSE;
    self->mic_pending = FALSE;
    self->mic_failed = FALSE;
  }
  refresh (self);
}

GMenuModel *
cui_audio_routes_get_menu (CuiAudioRoutes *self)
{
  return G_MENU_MODEL (self->menu);
}

GActionGroup *
cui_audio_routes_get_actions (CuiAudioRoutes *self)
{
  return G_ACTION_GROUP (self->actions);
}

gboolean
cui_audio_routes_get_managed (CuiAudioRoutes *self)
{
  return self->managed;
}

gboolean
cui_audio_routes_get_pending (CuiAudioRoutes *self)
{
  return self->pending;
}

gboolean
cui_audio_routes_get_ready (CuiAudioRoutes *self)
{
  return self->active && self->proxy && !self->pending
         && contains (self, self->selected);
}

gboolean
cui_audio_routes_get_failed (CuiAudioRoutes *self)
{
  return self->failed;
}

const char *
cui_audio_routes_get_selected (CuiAudioRoutes *self)
{
  return self->selected;
}

const char *
cui_audio_routes_get_label (CuiAudioRoutes *self)
{
  return self->label;
}

CallAudioMicState
cui_audio_routes_get_mic_state (CuiAudioRoutes *self)
{
  return self->mic_state;
}

gboolean
cui_audio_routes_get_mic_ready (CuiAudioRoutes *self)
{
  return self->active && self->proxy && !self->mic_pending
         && self->mic_state != CALL_AUDIO_MIC_UNKNOWN;
}

gboolean
cui_audio_routes_get_mic_pending (CuiAudioRoutes *self)
{
  return self->mic_pending;
}

gboolean
cui_audio_routes_get_mic_failed (CuiAudioRoutes *self)
{
  return self->mic_failed;
}
