/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "power-profile-quick-setting.h"

#include <gio/gio.h>
#include <glib/gi18n.h>

#define PPD_NAME "org.freedesktop.UPower.PowerProfiles"
#define PPD_PATH "/org/freedesktop/UPower/PowerProfiles"

struct _PhoshPowerProfileQuickSetting {
  PhoshQuickSetting parent;
  PhoshStatusIcon *info;
  PhoshStatusPage *status_page;
  GtkListBox *list_box;
  GtkLabel *error_label;
  GDBusProxy *proxy;
  GCancellable *cancellable;
  gboolean pending;
};

G_DEFINE_TYPE (PhoshPowerProfileQuickSetting, phosh_power_profile_quick_setting, PHOSH_TYPE_QUICK_SETTING)

static const char *
profile_label (const char *profile)
{
  if (g_strcmp0 (profile, "power-saver") == 0)
    return _("Power Saver");
  if (g_strcmp0 (profile, "performance") == 0)
    return _("Performance");
  return _("Balanced");
}

static gboolean
known_profile (const char *profile)
{
  return g_strcmp0 (profile, "power-saver") == 0 ||
    g_strcmp0 (profile, "balanced") == 0 || g_strcmp0 (profile, "performance") == 0;
}

static int
profile_rank (GtkListBoxRow *row)
{
  const char *profile = g_object_get_data (G_OBJECT (row), "profile");

  if (g_strcmp0 (profile, "performance") == 0)
    return 0;
  if (g_strcmp0 (profile, "balanced") == 0)
    return 1;
  return 2;
}

static int
compare_profiles (GtkListBoxRow *a, GtkListBoxRow *b, gpointer data)
{
  /* Match Settings regardless of the daemon's enumeration order. */
  return profile_rank (a) - profile_rank (b);
}

static void
refresh (PhoshPowerProfileQuickSetting *self)
{
  g_autoptr (GVariant) active = NULL;
  g_autoptr (GVariant) profiles = NULL;
  g_autoptr (GList) children = gtk_container_get_children (GTK_CONTAINER (self->list_box));
  g_autofree char *owner = self->proxy ? g_dbus_proxy_get_name_owner (self->proxy) : NULL;
  const char *selected = NULL;
  gboolean available;

  if (owner) {
    active = g_dbus_proxy_get_cached_property (self->proxy, "ActiveProfile");
    profiles = g_dbus_proxy_get_cached_property (self->proxy, "Profiles");
  }
  if (active && g_variant_is_of_type (active, G_VARIANT_TYPE_STRING))
    selected = g_variant_get_string (active, NULL);
  available = known_profile (selected) && profiles &&
    g_variant_is_of_type (profiles, G_VARIANT_TYPE ("aa{sv}"));
  gtk_widget_set_sensitive (GTK_WIDGET (self), available && !self->pending);
  phosh_status_icon_set_info (self->info, available ? profile_label (selected) : _("Power Mode"));
  phosh_status_icon_set_icon_name (self->info,
    g_strcmp0 (selected, "power-saver") == 0 ? "power-profile-power-saver-symbolic" :
    g_strcmp0 (selected, "performance") == 0 ? "power-profile-performance-symbolic" :
    "power-profile-balanced-symbolic");
  /* This selects among modes rather than toggling a feature on or off.
   * The label/icon and row checkmark identify the confirmed selection. */
  phosh_quick_setting_set_active (PHOSH_QUICK_SETTING (self), FALSE);
  for (GList *item = children; item; item = item->next)
    gtk_container_remove (GTK_CONTAINER (self->list_box), item->data);
  if (!available)
    return;

  for (gsize i = 0; i < g_variant_n_children (profiles); i++) {
    g_autoptr (GVariant) entry = g_variant_get_child_value (profiles, i);
    const char *profile = NULL;
    GtkWidget *row, *box, *label, *check;

    if (!g_variant_lookup (entry, "Profile", "&s", &profile) || !known_profile (profile))
      continue;
    row = gtk_list_box_row_new ();
    box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
    label = gtk_label_new (profile_label (profile));
    check = gtk_image_new_from_icon_name ("object-select-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_label_set_xalign (GTK_LABEL (label), 0);
    gtk_widget_set_opacity (check, g_str_equal (selected, profile) ? 1.0 : 0.0);
    gtk_container_set_border_width (GTK_CONTAINER (box), 12);
    gtk_box_pack_start (GTK_BOX (box), label, TRUE, TRUE, 0);
    gtk_box_pack_end (GTK_BOX (box), check, FALSE, FALSE, 0);
    gtk_container_add (GTK_CONTAINER (row), box);
    g_object_set_data_full (G_OBJECT (row), "profile", g_strdup (profile), g_free);
    gtk_list_box_insert (self->list_box, row, -1);
    gtk_widget_show_all (row);
  }
}

static void
properties_changed (GDBusProxy *proxy, GVariant *changed, char **invalidated,
                    PhoshPowerProfileQuickSetting *self)
{
  refresh (self);
}

static void
owner_changed (GDBusProxy *proxy, GParamSpec *pspec, PhoshPowerProfileQuickSetting *self)
{
  refresh (self);
}

static void
profile_set (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (PhoshPowerProfileQuickSetting) self = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);

  if (g_cancellable_is_cancelled (self->cancellable))
    return;
  self->pending = FALSE;
  gtk_widget_set_visible (GTK_WIDGET (self->error_label), reply == NULL);
  /* Only D-Bus property changes select/highlight a profile, never the tap. */
  refresh (self);
}

static void
on_row_activated (PhoshPowerProfileQuickSetting *self, GtkListBoxRow *row)
{
  const char *profile = g_object_get_data (G_OBJECT (row), "profile");
  g_autofree char *owner = self->proxy ? g_dbus_proxy_get_name_owner (self->proxy) : NULL;

  if (!owner || !known_profile (profile) || self->pending)
    return;
  self->pending = TRUE;
  gtk_widget_hide (GTK_WIDGET (self->error_label));
  gtk_widget_set_sensitive (GTK_WIDGET (self), FALSE);
  g_dbus_connection_call (g_dbus_proxy_get_connection (self->proxy), owner, PPD_PATH,
                          "org.freedesktop.DBus.Properties", "Set",
                          g_variant_new ("(ssv)", PPD_NAME, "ActiveProfile",
                                         g_variant_new_string (profile)),
                          NULL, G_DBUS_CALL_FLAGS_NONE, 10000, self->cancellable,
                          profile_set, g_object_ref (self));
}

static void
on_clicked (PhoshPowerProfileQuickSetting *self)
{
  if (phosh_quick_setting_get_can_show_status (PHOSH_QUICK_SETTING (self)))
    g_signal_emit_by_name (self, "show-status");
}

static void
proxy_ready (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (PhoshPowerProfileQuickSetting) self = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusProxy) proxy = g_dbus_proxy_new_for_bus_finish (result, &error);

  if (g_cancellable_is_cancelled (self->cancellable) || !proxy)
    return;
  self->proxy = g_steal_pointer (&proxy);
  g_signal_connect_object (self->proxy, "g-properties-changed",
                            G_CALLBACK (properties_changed), self, 0);
  g_signal_connect_object (self->proxy, "notify::g-name-owner",
                            G_CALLBACK (owner_changed), self, 0);
  refresh (self);
}

static void
on_destroy (PhoshPowerProfileQuickSetting *self)
{
  g_cancellable_cancel (self->cancellable);
  if (self->proxy)
    g_signal_handlers_disconnect_by_data (self->proxy, self);
}

static void
dispose (GObject *object)
{
  PhoshPowerProfileQuickSetting *self = PHOSH_POWER_PROFILE_QUICK_SETTING (object);

  g_clear_object (&self->proxy);
  g_clear_object (&self->cancellable);
  G_OBJECT_CLASS (phosh_power_profile_quick_setting_parent_class)->dispose (object);
}

static void
phosh_power_profile_quick_setting_class_init (PhoshPowerProfileQuickSettingClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = dispose;
  gtk_widget_class_set_template_from_resource (widget_class,
    "/mobi/phosh/plugins/power-profile-quick-setting/qs.ui");
  gtk_widget_class_bind_template_child (widget_class, PhoshPowerProfileQuickSetting, info);
  gtk_widget_class_bind_template_child (widget_class, PhoshPowerProfileQuickSetting, status_page);
  gtk_widget_class_bind_template_child (widget_class, PhoshPowerProfileQuickSetting, list_box);
  gtk_widget_class_bind_template_child (widget_class, PhoshPowerProfileQuickSetting, error_label);
  gtk_widget_class_bind_template_callback (widget_class, on_clicked);
  gtk_widget_class_bind_template_callback (widget_class, on_row_activated);
}

static void
phosh_power_profile_quick_setting_init (PhoshPowerProfileQuickSetting *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  gtk_list_box_set_sort_func (self->list_box, compare_profiles, NULL, NULL);
  self->cancellable = g_cancellable_new ();
  g_signal_connect (self, "destroy", G_CALLBACK (on_destroy), NULL);
  refresh (self);
  g_dbus_proxy_new_for_bus (G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_NONE, NULL,
                            PPD_NAME, PPD_PATH, PPD_NAME, self->cancellable,
                            proxy_ready, g_object_ref (self));
}
