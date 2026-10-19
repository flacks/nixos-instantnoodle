/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <call-ui.h>
#include "cui-audio-route-button.h"
#include "dummy-call.h"

static void
assert_stack (GtkWidget *widget, guint *count)
{
  if (GTK_IS_STACK (widget)
      && gtk_stack_get_child_by_name (GTK_STACK (widget), "routes")) {
    GtkWidget *legacy
      = gtk_stack_get_child_by_name (GTK_STACK (widget), "legacy");
    GtkWidget *menu
      = gtk_stack_get_child_by_name (GTK_STACK (widget), "routes");
    g_assert_true (GTK_IS_TOGGLE_BUTTON (legacy));
    g_assert_true (GTK_IS_MENU_BUTTON (menu));
    g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (widget)), ==,
                     "legacy");
    g_assert_nonnull (gtk_menu_button_get_menu_model (GTK_MENU_BUTTON (menu)));
    (*count)++;
  }
#if GTK_MAJOR_VERSION >= 4
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child;
       child = gtk_widget_get_next_sibling (child))
    assert_stack (child, count);
#else
  if (GTK_IS_CONTAINER (widget)) {
    g_autoptr (GList) children
      = gtk_container_get_children (GTK_CONTAINER (widget));
    for (GList *child = children; child; child = child->next)
      assert_stack (child->data, count);
  }
#endif
}

static void
test_display (void)
{
  guint count = 0;
  g_autoptr (CuiDummyCall) call = cui_dummy_call_new ();
  GtkWidget *display;

  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING,
                         "libcallaudio not initialized");
  display = GTK_WIDGET (cui_call_display_new (CUI_CALL (call)));
  g_test_assert_expected_messages ();
  g_object_ref_sink (display);
  assert_stack (display, &count);
  g_assert_cmpuint (count, ==, 1);
  cui_call_display_set_call (CUI_CALL_DISPLAY (display), NULL);
#if GTK_MAJOR_VERSION < 4
  gtk_widget_destroy (display);
#endif
  g_assert_finalize_object (display);
}

static void
test_widget_lifetime (void)
{
  /* Dispose the attached widgets while discovery is pending, then let the
   * model change. No widget callback may retain dangling child pointers. */
  g_autoptr (CuiAudioRoutes) routes = cui_audio_routes_new ();
  GtkWidget *grid = gtk_grid_new ();
  GtkWidget *speaker = gtk_toggle_button_new ();
  GtkWidget *label = gtk_label_new ("Speaker");
  g_object_ref_sink (grid);
  gtk_grid_attach (GTK_GRID (grid), speaker, 1, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), label, 1, 1, 1, 1);
  cui_audio_route_button_attach (routes, GTK_TOGGLE_BUTTON (speaker));
#if GTK_MAJOR_VERSION < 4
  gtk_widget_destroy (grid);
#endif
  g_assert_finalize_object (grid);
  cui_audio_routes_set_active (routes, TRUE);
  cui_audio_routes_set_active (routes, FALSE);
}

static void
set_elapsed (CuiDummyCall *call, guint seconds)
{
  g_object_set_data (G_OBJECT (call), "test-active-time", GUINT_TO_POINTER (seconds));
  g_object_notify (G_OBJECT (call), "active-time");
}

static void
test_held_status (void)
{
  g_autoptr (CuiDummyCall) call = cui_dummy_call_new ();
  GtkWidget *display;
  GtkLabel *status;

  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  display = GTK_WIDGET (cui_call_display_new (CUI_CALL (call)));
  g_test_assert_expected_messages ();
  g_object_ref_sink (display);
  status = GTK_LABEL (gtk_widget_get_template_child (display, CUI_TYPE_CALL_DISPLAY, "status"));
  g_assert_nonnull (status);

  cui_dummy_call_set_state (call, CUI_CALL_STATE_ACTIVE);
  set_elapsed (call, 83);
  g_assert_cmpstr (gtk_label_get_text (status), ==, "01:23");
  cui_dummy_call_set_state (call, CUI_CALL_STATE_HELD);
  g_assert_cmpstr (gtk_label_get_text (status), ==, "Call held · 01:23");
  set_elapsed (call, 84);
  g_assert_cmpstr (gtk_label_get_text (status), ==, "Call held · 01:24");
  set_elapsed (call, 85);
  g_assert_cmpstr (gtk_label_get_text (status), ==, "Call held · 01:25");
  cui_dummy_call_set_state (call, CUI_CALL_STATE_ACTIVE);
  g_assert_cmpstr (gtk_label_get_text (status), ==, "01:25");
  set_elapsed (call, 86);
  g_assert_cmpstr (gtk_label_get_text (status), ==, "01:26");
  cui_dummy_call_set_state (call, CUI_CALL_STATE_HELD);
  cui_dummy_call_set_state (call, CUI_CALL_STATE_DISCONNECTED);
  g_assert_cmpstr (gtk_label_get_text (status), ==,
                   cui_call_state_to_string (CUI_CALL_STATE_DISCONNECTED));
  cui_call_display_set_call (CUI_CALL_DISPLAY (display), NULL);
  g_assert_cmpstr (gtk_label_get_text (status), ==, "");
#if GTK_MAJOR_VERSION < 4
  gtk_widget_destroy (display);
#endif
  g_assert_finalize_object (display);
}

#if GTK_MAJOR_VERSION < 4
static GtkWidget *
find_mute (GtkWidget *widget)
{
  if (gtk_style_context_has_class (gtk_widget_get_style_context (widget), "call-mute"))
    return widget;
  if (GTK_IS_CONTAINER (widget)) {
    g_autoptr (GList) children = gtk_container_get_children (GTK_CONTAINER (widget));
    for (GList *child = children; child; child = child->next) {
      GtkWidget *found = find_mute (child->data);
      if (found)
        return found;
    }
  }
  return NULL;
}

static void
test_mute_focus_style (void)
{
  g_autoptr (GtkCssProvider) theme = gtk_css_provider_new ();
  GdkRGBA focused, muted;
  GtkWidget *display, *button;
  GtkStyleContext *context;

  /* Reproduce the shell's later generic focus rule, at the same priority. */
  gtk_css_provider_load_from_data (theme,
    "@define-color theme_selected_bg_color #ff0000;"
    "@define-color theme_selected_fg_color #ffffff;"
    "button:focus { background: #0000ff; }"
    "* { transition: none; }", -1, NULL);
  gtk_style_context_add_provider_for_screen (gdk_screen_get_default (),
    GTK_STYLE_PROVIDER (theme), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  display = GTK_WIDGET (cui_call_display_new (NULL));
  g_test_assert_expected_messages ();
  g_object_ref_sink (display);
  button = find_mute (display);
  g_assert_nonnull (button);
  context = gtk_widget_get_style_context (button);
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  gtk_style_context_get_background_color (context, GTK_STATE_FLAG_FOCUSED, &focused);
  gtk_style_context_get_background_color (context,
    GTK_STATE_FLAG_FOCUSED | GTK_STATE_FLAG_CHECKED, &muted);
G_GNUC_END_IGNORE_DEPRECATIONS
  g_assert_false (gdk_rgba_equal (&focused, &muted));
  g_assert_cmpfloat_with_epsilon (muted.red, 1.0, 0.001);
  g_assert_cmpfloat_with_epsilon (muted.blue, 0.0, 0.001);
  g_assert_cmpfloat_with_epsilon (muted.alpha, 1.0, 0.001);
  g_assert_cmpfloat_with_epsilon (focused.alpha, 0.08, 0.001);
  gtk_widget_destroy (display);
  g_assert_finalize_object (display);
  gtk_style_context_remove_provider_for_screen (gdk_screen_get_default (), GTK_STYLE_PROVIDER (theme));
}
#endif

int
main (int argc, char **argv)
{
  int status;

  gtk_test_init (&argc, &argv, NULL);
  cui_init (FALSE);
  g_test_add_func ("/routes/display-template", test_display);
  g_test_add_func ("/routes/widget-lifetime", test_widget_lifetime);
  g_test_add_func ("/routes/held-status", test_held_status);
#if GTK_MAJOR_VERSION < 4
  g_test_add_func ("/routes/mute-focus-style", test_mute_focus_style);
#endif
  status = g_test_run ();
  cui_uninit ();
  return status;
}
