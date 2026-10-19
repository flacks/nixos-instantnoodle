/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "cui-audio-route-button.h"
#include <call-ui.h>

/* Share the private D-Bus server with the model checks. The executable below
 * drives a generated GTK menu item instead of calling the model action. */
int routes_model_fixture_main (int argc, char **argv);
#define main routes_model_fixture_main
#include "test-routes.c"
#undef main

static GtkWidget *
find_route_item (GtkWidget *widget, const char *id)
{
  if (GTK_IS_ACTIONABLE (widget)) {
    const char *action = gtk_actionable_get_action_name (GTK_ACTIONABLE (widget));
    GVariant *target = gtk_actionable_get_action_target_value (GTK_ACTIONABLE (widget));

    if (g_strcmp0 (action, "call-route.select") == 0 && target &&
        g_variant_is_of_type (target, G_VARIANT_TYPE_STRING) &&
        g_str_equal (g_variant_get_string (target, NULL), id))
      return widget;
  }
  /* GTK's generated model buttons may keep their action in a private helper
   * instead of publishing GtkActionable properties. Both pinned GTK versions
   * expose their displayed text, so locate the same generated speaker item. */
  if (g_str_equal (G_OBJECT_TYPE_NAME (widget), "GtkModelButton")) {
    g_autofree char *text = NULL;

    g_object_get (widget, "text", &text, NULL);
    if (g_strcmp0 (text, "Speaker") == 0)
      return widget;
  }
#if GTK_MAJOR_VERSION >= 4
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child;
       child = gtk_widget_get_next_sibling (child)) {
    GtkWidget *found = find_route_item (child, id);

    if (found)
      return found;
  }
#else
  if (GTK_IS_CONTAINER (widget)) {
    g_autoptr (GList) children = gtk_container_get_children (GTK_CONTAINER (widget));

    for (GList *child = children; child; child = child->next) {
      GtkWidget *found = find_route_item (child->data, id);

      if (found)
        return found;
    }
  }
#endif
  return NULL;
}

static void
test_menu_action (Fixture *f, gconstpointer data)
{
  GtkWidget *grid = gtk_grid_new ();
  GtkWidget *speaker = gtk_toggle_button_new ();
  GtkWidget *label = gtk_label_new ("Speaker");
  GtkWidget *stack, *button, *item, *popover;
#if GTK_MAJOR_VERSION >= 4
  GtkWidget *window = gtk_window_new ();

  gtk_window_set_child (GTK_WINDOW (window), grid);
#else
  GtkWidget *window = gtk_window_new (GTK_WINDOW_TOPLEVEL);

  gtk_container_add (GTK_CONTAINER (window), grid);
#endif

  gtk_grid_attach (GTK_GRID (grid), speaker, 1, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), label, 1, 1, 1, 1);
  cui_audio_route_button_attach (f->model, GTK_TOGGLE_BUTTON (speaker));
  stack = gtk_grid_get_child_at (GTK_GRID (grid), 1, 0);
  button = gtk_stack_get_child_by_name (GTK_STACK (stack), "routes");
  g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (stack)),
                   ==, "routes");
  g_assert_true (gtk_widget_get_sensitive (button));
#if GTK_MAJOR_VERSION >= 4
  g_assert_false (gtk_menu_button_get_always_show_arrow (GTK_MENU_BUTTON (button)));
#endif
#if GTK_MAJOR_VERSION < 4
  gtk_widget_show_all (window);
#endif
  gtk_window_present (GTK_WINDOW (window));
  popover = GTK_WIDGET (gtk_menu_button_get_popover (GTK_MENU_BUTTON (button)));
  g_assert_nonnull (popover);
  item = find_route_item (popover, "speaker");
  g_assert_nonnull (item);
#if GTK_MAJOR_VERSION >= 4
  gtk_popover_popup (GTK_POPOVER (popover));
  WAIT (gtk_widget_get_mapped (item));
  g_assert_true (gtk_widget_activate (item));
#else
  /* This is the generated button's real activation path, including its action
   * helper. It avoids GTK3's theme SVG-loader requirement for a mapped popup. */
  gtk_button_clicked (GTK_BUTTON (item));
#endif
  WAIT (f->pending != NULL);
  g_assert_cmpstr (f->requested, ==, "speaker");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==, "Switching…");
  g_assert_false (gtk_widget_get_sensitive (button));
  assert_selected (f, "earpiece");
  reply (f, TRUE);
  WAIT (!cui_audio_routes_get_pending (f->model));
  assert_selected (f, "earpiece");
  publish (f, "speaker", TRUE);
  WAIT (g_str_equal (gtk_label_get_text (GTK_LABEL (label)), "Speaker"));
  assert_selected (f, "speaker");
  publish (f, "", FALSE);
  WAIT (!cui_audio_routes_get_ready (f->model));
  g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (stack)),
                   ==, "routes");
  g_assert_false (gtk_widget_get_sensitive (button));
#if GTK_MAJOR_VERSION >= 4
  gtk_window_destroy (GTK_WINDOW (window));
#else
  gtk_widget_destroy (window);
#endif
}

static void
test_mute_action (Fixture *f, gconstpointer data)
{
  GtkWidget *grid = gtk_grid_new ();
  GtkWidget *button = gtk_toggle_button_new ();
  GtkWidget *image = gtk_image_new ();
  GtkWidget *label = gtk_label_new ("Mute");

  g_object_ref_sink (grid);
#if GTK_MAJOR_VERSION >= 4
  gtk_button_set_child (GTK_BUTTON (button), image);
#else
  gtk_container_add (GTK_CONTAINER (button), image);
#endif
  gtk_grid_attach (GTK_GRID (grid), button, 0, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), label, 0, 1, 1, 1);
  cui_audio_mute_button_attach (f->model, GTK_TOGGLE_BUTTON (button));
  g_assert_true (gtk_widget_get_sensitive (button));
  g_assert_false (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (button)));
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (button), TRUE);
  WAIT (f->pending != NULL);
  g_assert_true (f->requested_mute);
  g_assert_false (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (button)));
  g_assert_false (gtk_widget_get_sensitive (button));
  reply (f, TRUE);
  WAIT (!cui_audio_routes_get_mic_pending (f->model));
  g_assert_false (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (button)));
  publish_mic (f, CALL_AUDIO_MIC_OFF);
  WAIT (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (button)));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==, "Muted");
  g_assert_cmpuint (f->requests, ==, 1);
  publish_mic (f, CALL_AUDIO_MIC_ON);
  WAIT (!gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (button)));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==, "Mute");
  g_assert_cmpuint (f->requests, ==, 1);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (button), TRUE);
  WAIT (f->pending != NULL);
  reply (f, FALSE);
  WAIT (cui_audio_routes_get_mic_failed (f->model));
  g_assert_false (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (button)));
  g_assert_true (gtk_widget_get_sensitive (button));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==, "Try again");
  /* The owner can publish its requested state before hardware application
   * fails. Keep that checked state, but make the failed command visible. */
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (button), TRUE);
  WAIT (f->pending != NULL);
  publish_mic (f, CALL_AUDIO_MIC_OFF);
  WAIT (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (button)));
  reply (f, FALSE);
  WAIT (cui_audio_routes_get_mic_failed (f->model));
  g_assert_true (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (button)));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==, "Try again");
  g_assert_true (gtk_widget_get_sensitive (button));
  name_call (f, "ReleaseName");
  WAIT (!gtk_widget_get_sensitive (button));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==, "Mic unavailable");
#if GTK_MAJOR_VERSION < 4
  gtk_widget_destroy (grid);
#endif
  g_assert_finalize_object (grid);
}

int
main (int argc, char **argv)
{
  int result;

  g_setenv ("LANGUAGE", "C", TRUE);
  gtk_test_init (&argc, &argv, NULL);
  cui_init (FALSE);
  g_test_add ("/routes/menu-action", Fixture, NULL, setup, test_menu_action, teardown);
  g_test_add ("/routes/mute-action", Fixture, NULL, setup, test_mute_action, teardown);
  result = g_test_run ();
  cui_uninit ();
  return result;
}
