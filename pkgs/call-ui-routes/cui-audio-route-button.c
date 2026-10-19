/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "cui-config.h"
#include "cui-audio-route-button.h"
#include <glib/gi18n-lib.h>

static void
update_stack (CuiAudioRoutes *routes, GtkStack *stack)
{
  gtk_stack_set_visible_child_name (
    stack, cui_audio_routes_get_managed (routes) ? "routes" : "legacy");
}

static void
update_label (CuiAudioRoutes *routes, GtkLabel *label)
{
  const char *id = cui_audio_routes_get_selected (routes);
  const char *text = _ ("Audio");

  if (!cui_audio_routes_get_managed (routes))
    text = _ ("Speaker");
  else if (cui_audio_routes_get_pending (routes))
    text = _ ("Switching…");
  else if (cui_audio_routes_get_failed (routes))
    text = _ ("Try again");
  else if (!*id)
    text = _ ("Unavailable");
  else if (g_str_equal (id, "earpiece"))
    text = _ ("Earpiece");
  else if (g_str_equal (id, "speaker"))
    text = _ ("Speaker");
  else if (g_str_has_prefix (id, "bluetooth:"))
    text = _ ("Bluetooth");
  gtk_label_set_text (label, text);
}

static void
update_button (CuiAudioRoutes *routes, GtkMenuButton *button)
{
  const char      *id = cui_audio_routes_get_selected (routes);
  const char      *icon = "audio-headphones-symbolic";
  const char      *label = cui_audio_routes_get_label (routes);
  g_autofree char *tooltip = NULL;
  GtkImage        *image = g_object_get_data (G_OBJECT (button), "route-image");

  if (g_str_equal (id, "speaker"))
    icon = "audio-speakers-symbolic";
  else if (g_str_has_prefix (id, "bluetooth:"))
    icon = "audio-headset-symbolic";
  else if (g_str_equal (id, "earpiece"))
    icon = "call-start-symbolic";
#if GTK_MAJOR_VERSION >= 4
  gtk_image_set_from_icon_name (image, icon);
#else
  gtk_image_set_from_icon_name (image, icon, GTK_ICON_SIZE_BUTTON);
#endif
  gtk_widget_set_sensitive (GTK_WIDGET (button),
                            cui_audio_routes_get_ready (routes));
  if (cui_audio_routes_get_failed (routes))
    tooltip = g_strdup (
      _ ("Could not change call audio. Choose a route to try again."));
  else if (cui_audio_routes_get_pending (routes))
    tooltip = g_strdup (_ ("Switching call audio…"));
  else if (*label)
    tooltip = g_strdup_printf (_ ("Call audio: %s"), label);
  else
    tooltip = g_strdup (_ ("Call audio unavailable"));
  gtk_widget_set_tooltip_text (GTK_WIDGET (button), tooltip);
#if GTK_MAJOR_VERSION >= 4
  gtk_accessible_update_property (GTK_ACCESSIBLE (button),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, tooltip, -1);
#else
  atk_object_set_name (gtk_widget_get_accessible (GTK_WIDGET (button)),
                       tooltip);
#endif
}

/* Both libcall-ui generations have the speaker button at (1, 0), with its
 * label directly below. Keep the existing toggle and signal for old daemons,
 * and switch to a native menu only when the route owner advertises support. */
void
cui_audio_route_button_attach (CuiAudioRoutes *routes, GtkToggleButton *speaker)
{
  GtkWidget *grid = gtk_widget_get_parent (GTK_WIDGET (speaker));
  GtkWidget *label;
  GtkWidget *stack = gtk_stack_new ();
  GtkWidget *button = gtk_menu_button_new ();
  GtkWidget *image = gtk_image_new ();

  g_return_if_fail (GTK_IS_GRID (grid));
  label = gtk_grid_get_child_at (GTK_GRID (grid), 1, 1);
  g_return_if_fail (GTK_IS_LABEL (label));
  g_object_ref (speaker);
#if GTK_MAJOR_VERSION >= 4
  gtk_grid_remove (GTK_GRID (grid), GTK_WIDGET (speaker));
  gtk_menu_button_set_child (GTK_MENU_BUTTON (button), image);
  gtk_menu_button_set_always_show_arrow (GTK_MENU_BUTTON (button), FALSE);
  gtk_widget_add_css_class (button, "circular");
#else
  gtk_container_remove (GTK_CONTAINER (grid), GTK_WIDGET (speaker));
  gtk_container_add (GTK_CONTAINER (button), image);
  gtk_menu_button_set_use_popover (GTK_MENU_BUTTON (button), TRUE);
  gtk_style_context_add_class (gtk_widget_get_style_context (button),
                               "circular");
#endif
  gtk_image_set_pixel_size (GTK_IMAGE (image), 32);
  g_object_set_data (G_OBJECT (button), "route-image", image);
  gtk_widget_set_size_request (button, 72, 72);
  gtk_widget_set_halign (stack, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (stack, GTK_ALIGN_START);
  gtk_widget_insert_action_group (button, "call-route",
                                  cui_audio_routes_get_actions (routes));
  gtk_menu_button_set_menu_model (GTK_MENU_BUTTON (button),
                                  cui_audio_routes_get_menu (routes));
  gtk_stack_add_named (GTK_STACK (stack), GTK_WIDGET (speaker), "legacy");
  gtk_stack_add_named (GTK_STACK (stack), button, "routes");
  g_object_unref (speaker);
  gtk_grid_attach (GTK_GRID (grid), stack, 1, 0, 1, 1);
#if GTK_MAJOR_VERSION < 4
  gtk_widget_show_all (stack);
#endif
  g_signal_connect_object (routes, "changed", G_CALLBACK (update_stack), stack,
                           0);
  g_signal_connect_object (routes, "changed", G_CALLBACK (update_button),
                           button, 0);
  g_signal_connect_object (routes, "changed", G_CALLBACK (update_label), label,
                           0);
  update_stack (routes, GTK_STACK (stack));
  update_button (routes, GTK_MENU_BUTTON (button));
  update_label (routes, GTK_LABEL (label));
}

static void
mute_toggled (GtkToggleButton *button, CuiAudioRoutes *routes)
{
  cui_audio_routes_mute (routes, gtk_toggle_button_get_active (button));
}

static void
update_mute_label (CuiAudioRoutes *routes, GtkLabel *label)
{
  CallAudioMicState state = cui_audio_routes_get_mic_state (routes);
  const char *text = state == CALL_AUDIO_MIC_OFF ? _ ("Muted") : _ ("Mute");

  if (state == CALL_AUDIO_MIC_UNKNOWN)
    text = _ ("Mic unavailable");
  else if (cui_audio_routes_get_mic_pending (routes))
    text = _ ("Updating…");
  else if (cui_audio_routes_get_mic_failed (routes))
    text = _ ("Try again");
  gtk_label_set_text (label, text);
}

static void
update_mute (CuiAudioRoutes *routes, GtkToggleButton *button)
{
  CallAudioMicState state = cui_audio_routes_get_mic_state (routes);
  const char *icon = state == CALL_AUDIO_MIC_OFF
                      ? "microphone-sensitivity-muted-symbolic"
                      : "microphone-sensitivity-high-symbolic";
  const char *text = state == CALL_AUDIO_MIC_OFF
                      ? _ ("Microphone muted") : _ ("Microphone on");
  GtkWidget *image;

  /* Rendering a property update must never issue another mute command. */
  g_signal_handlers_block_by_func (button, mute_toggled, routes);
  gtk_toggle_button_set_active (button, state == CALL_AUDIO_MIC_OFF);
  g_signal_handlers_unblock_by_func (button, mute_toggled, routes);
  gtk_widget_set_sensitive (GTK_WIDGET (button),
                            cui_audio_routes_get_mic_ready (routes));
  if (state == CALL_AUDIO_MIC_UNKNOWN)
    text = _ ("Microphone state unavailable");
  else if (cui_audio_routes_get_mic_failed (routes))
    text = _ ("Could not change microphone state. Try again.");
  else if (cui_audio_routes_get_mic_pending (routes))
    text = _ ("Changing microphone state…");
  gtk_widget_set_tooltip_text (GTK_WIDGET (button), text);
#if GTK_MAJOR_VERSION >= 4
  image = gtk_button_get_child (GTK_BUTTON (button));
  gtk_image_set_from_icon_name (GTK_IMAGE (image), icon);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
#else
  image = gtk_bin_get_child (GTK_BIN (button));
  gtk_image_set_from_icon_name (GTK_IMAGE (image), icon, GTK_ICON_SIZE_BUTTON);
  atk_object_set_name (gtk_widget_get_accessible (GTK_WIDGET (button)), text);
#endif
}

void
cui_audio_mute_button_attach (CuiAudioRoutes *routes, GtkToggleButton *button)
{
  GtkWidget *grid = gtk_widget_get_parent (GTK_WIDGET (button));
  GtkWidget *label;

  g_return_if_fail (GTK_IS_GRID (grid));
  label = gtk_grid_get_child_at (GTK_GRID (grid), 0, 1);
  g_return_if_fail (GTK_IS_LABEL (label));
#if GTK_MAJOR_VERSION >= 4
  gtk_widget_add_css_class (GTK_WIDGET (button), "call-mute");
#else
  g_autoptr (GtkCssProvider) style = gtk_css_provider_new ();
  GtkStyleContext *context = gtk_widget_get_style_context (GTK_WIDGET (button));

  gtk_style_context_add_class (context, "call-mute");
  /* A shell may install a later screen-wide button theme at this priority.
   * Keep this control's checked/focus distinction local to its own context. */
  gtk_css_provider_load_from_resource (style, "/org/gnome/CallUI/style.css");
  gtk_style_context_add_provider (context, GTK_STYLE_PROVIDER (style),
                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
#endif
  g_signal_connect_object (button, "toggled", G_CALLBACK (mute_toggled), routes,
                           0);
  g_signal_connect_object (routes, "changed", G_CALLBACK (update_mute), button,
                           0);
  g_signal_connect_object (routes, "changed", G_CALLBACK (update_mute_label),
                           label, 0);
  update_mute (routes, button);
  update_mute_label (routes, GTK_LABEL (label));
}
