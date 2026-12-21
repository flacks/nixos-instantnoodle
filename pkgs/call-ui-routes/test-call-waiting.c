/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <adwaita.h>
#include <call-ui.h>
#include <libcallaudio.h>
#include "calls-call-window.h"
#include "calls-call-selector-item.h"
#include "calls-manager.h"
#include "calls-ui-call-data.h"
#include "mock-call.h"
#include "calls-mm-call.h"

static GtkApplication *app;

typedef enum {
  EARLY_HANGUP,
  DECLINE,
  MODEM_WAITING,
  ORIGIN_LOST,
  ANSWER,
  BACKGROUND_REMOVED,
  SAME_CALLER,
} Scenario;

static void
assert_display (CallsCallWindow *window, CallsUiCallData *expected)
{
  GtkStack *pages = GTK_STACK (gtk_widget_get_template_child (GTK_WIDGET (window),
                                                              CALLS_TYPE_CALL_WINDOW, "main_stack"));
  GtkStack *calls = GTK_STACK (gtk_widget_get_template_child (GTK_WIDGET (window),
                                                              CALLS_TYPE_CALL_WINDOW, "call_stack"));
  GtkWidget *display = gtk_stack_get_visible_child (calls);
  g_assert_cmpstr (gtk_stack_get_visible_child_name (pages), ==, "active-call");
  g_assert_true (CUI_IS_CALL_DISPLAY (display));
  g_assert_true (cui_call_display_get_call (CUI_CALL_DISPLAY (display)) == CUI_CALL (expected));
  g_assert_true (gtk_widget_get_mapped (display));
  g_assert_true (gtk_widget_is_sensitive (display));
}

/* Check the allocated page, including both the incoming action row and
 * the active controls. A full-width page spreads the buttons apart. */
static void
assert_compact_page (CallsCallWindow *window)
{
  GtkWidget *stack = GTK_WIDGET (gtk_widget_get_template_child (GTK_WIDGET (window),
                                                               CALLS_TYPE_CALL_WINDOW, "call_stack"));
  GtkWidget *page = gtk_stack_get_visible_child (GTK_STACK (stack));

  gtk_test_widget_wait_for_draw (GTK_WIDGET (window));
  g_assert_cmpint (gtk_widget_get_width (GTK_WIDGET (window)), >, 400);
  g_assert_cmpint (gtk_widget_get_width (page), ==, 300);
}

static void
assert_status (CallsCallWindow *window, int index, CuiCallState state)
{
  GtkFlowBox *box = GTK_FLOW_BOX (gtk_widget_get_template_child (GTK_WIDGET (window),
                                                                 CALLS_TYPE_CALL_WINDOW, "call_selector"));
  GtkWidget *item = gtk_flow_box_child_get_child (gtk_flow_box_get_child_at_index (box, index));
  GtkLabel *status = GTK_LABEL (gtk_widget_get_template_child (item, CALLS_TYPE_CALL_SELECTOR_ITEM,
                                                               "status"));
  g_assert_cmpstr (gtk_label_get_text (status), ==, cui_call_state_to_string (state));
}

static void
waiting_call (gconstpointer data)
{
  Scenario scenario = GPOINTER_TO_INT (data);
  CallsManager *manager = calls_manager_get_default ();
  CallsCallWindow *window = calls_call_window_new (app);
  /* Keep audio and contacts off the live system. The SIP type here skips
   * the cellular audio-mode requests in the shared display widget. */
  g_autoptr (CallsCall) first = g_object_new (CALLS_TYPE_MOCK_CALL, "id", "first",
                                             "call-type", CALLS_CALL_TYPE_SIP_VOICE, NULL);
  g_autoptr (CallsCall) second = g_object_new (CALLS_TYPE_MOCK_CALL, "inbound", TRUE,
                                              "id", scenario == SAME_CALLER ? "first" : "second",
                                              "call-type", CALLS_CALL_TYPE_SIP_VOICE, NULL);
  g_autoptr (MMCall) proxy = NULL;
  g_autoptr (CallsUiCallData) active = NULL;
  g_autoptr (CallsUiCallData) incoming = NULL;

  if (scenario == SAME_CALLER)
    gtk_window_set_default_size (GTK_WINDOW (window), 480, 360);
  else if (scenario == DECLINE)
    gtk_window_set_default_size (GTK_WINDOW (window), 520, 980);
  calls_call_set_state (first, CALLS_CALL_STATE_ACTIVE);
  active = calls_ui_call_data_new (first, "fixture");
  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  g_signal_emit_by_name (manager, "ui-call-added", active);
  g_test_assert_expected_messages ();
  assert_display (window, active);

  if (scenario == MODEM_WAITING) {
    /* Replay the cellular wrapper's WAITING path without using a modem.
     * This incoming call never enters speech mode. */
    proxy = g_object_new (MM_TYPE_CALL,
                          "g-object-path", "/org/freedesktop/ModemManager1/Call/2",
                          NULL);
    g_dbus_proxy_set_cached_property (G_DBUS_PROXY (proxy), "Direction",
                                      g_variant_new_int32 (MM_CALL_DIRECTION_INCOMING));
    g_dbus_proxy_set_cached_property (G_DBUS_PROXY (proxy), "State",
                                      g_variant_new_int32 (MM_CALL_STATE_WAITING));
    g_clear_object (&second);
    second = CALLS_CALL (calls_mm_call_new (proxy));
    g_assert_true (calls_call_get_inbound (second));
    g_assert_cmpint (calls_call_get_state (second), ==, CALLS_CALL_STATE_INCOMING);
  } else {
    calls_call_set_state (second, CALLS_CALL_STATE_INCOMING);
  }
  incoming = calls_ui_call_data_new (second, "fixture");
  g_signal_emit_by_name (manager, "ui-call-added", incoming);
  assert_display (window, active);
  if (scenario == EARLY_HANGUP) {
    /* The modem can reject the second call before its UI delay expires. */
    g_assert_false (calls_ui_call_data_get_ui_active (incoming));
    calls_call_set_state (second, CALLS_CALL_STATE_DISCONNECTED);
    g_signal_emit_by_name (manager, "ui-call-removed", incoming);
    assert_display (window, active);
    g_assert_finalize_object (g_steal_pointer (&incoming));
    calls_call_hang_up (first);
    g_signal_emit_by_name (manager, "ui-call-removed", active);
    gtk_window_destroy (GTK_WINDOW (window));
    return;
  }
  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  while (!calls_ui_call_data_get_ui_active (incoming))
    g_main_context_iteration (NULL, TRUE);
  g_test_assert_expected_messages ();
  assert_display (window, incoming);
  assert_status (window, 1, CUI_CALL_STATE_INCOMING);
  if (scenario == DECLINE || scenario == SAME_CALLER)
    assert_compact_page (window);

  if (scenario == BACKGROUND_REMOVED) {
    calls_call_hang_up (first);
    assert_display (window, incoming);
    g_signal_emit_by_name (manager, "ui-call-removed", active);
    assert_display (window, incoming);
    calls_call_hang_up (second);
    g_signal_emit_by_name (manager, "ui-call-removed", incoming);
    g_assert_false (gtk_widget_get_visible (GTK_WIDGET (window)));
    gtk_window_destroy (GTK_WINDOW (window));
    return;
  }

  if (scenario == ANSWER) {
    calls_call_set_state (first, CALLS_CALL_STATE_HELD);
    calls_call_answer (second);
    assert_display (window, incoming);
    assert_status (window, 0, CUI_CALL_STATE_HELD);
    assert_status (window, 1, CUI_CALL_STATE_ACTIVE);
  }
  if (scenario == ORIGIN_LOST) {
    /* A provider can drop the object with no final state notification. */
    g_signal_emit_by_name (manager, "ui-call-removed", incoming);
    assert_display (window, active);
    calls_call_set_state (second, CALLS_CALL_STATE_DISCONNECTED);
    assert_display (window, active);
    calls_call_hang_up (first);
    g_signal_emit_by_name (manager, "ui-call-removed", active);
    g_assert_false (gtk_widget_get_visible (GTK_WIDGET (window)));
    gtk_window_destroy (GTK_WINDOW (window));
    return;
  }
  if (scenario == MODEM_WAITING)
    g_signal_emit_by_name (proxy, "state-changed", MM_CALL_STATE_WAITING,
                           MM_CALL_STATE_TERMINATED, MM_CALL_STATE_REASON_REFUSED_OR_BUSY);
  else
    calls_call_hang_up (second);
  /* The manager keeps ended calls for another three seconds. */
  assert_display (window, active);
  if (scenario == ANSWER)
    calls_call_set_state (first, CALLS_CALL_STATE_ACTIVE);
  g_signal_emit_by_name (manager, "ui-call-removed", incoming);
  assert_display (window, active);
  assert_status (window, 0, CUI_CALL_STATE_ACTIVE);
  if (scenario == DECLINE || scenario == SAME_CALLER)
    assert_compact_page (window);
  calls_call_hang_up (first);
  g_signal_emit_by_name (manager, "ui-call-removed", active);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (window)));
  gtk_window_destroy (GTK_WINDOW (window));
}

/* Keep the real cellular display path in the test without contacting
 * the handset audio service. The display is statically linked here. */
gboolean
call_audio_select_mode_async (CallAudioMode mode, CallAudioCallback cb, gpointer data)
{
  return TRUE;
}

static void
set_modem_state (MMCall *proxy, MMCallState state)
{
  MMCallState before = mm_call_get_state (proxy);
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (proxy), "State", g_variant_new_int32 (state));
  g_signal_emit_by_name (proxy, "state-changed", before, state, MM_CALL_STATE_REASON_UNKNOWN);
}

static void
assert_button_icon (GtkWidget *button)
{
  GtkIconTheme *theme = gtk_icon_theme_get_for_display (gtk_widget_get_display (button));
  GtkWidget *image = gtk_button_get_child (GTK_BUTTON (button));
  const char *icon = gtk_image_get_icon_name (GTK_IMAGE (image));

  g_assert_nonnull (icon);
  g_test_message ("Checking button icon %s", icon);
  g_assert_true (gtk_icon_theme_has_icon (theme, icon));
}


static GtkWidget *
assert_switch (CallsCallWindow *window, const char *text, gboolean available)
{
  GtkStack *stack = GTK_STACK (gtk_widget_get_template_child (GTK_WIDGET (window),
                                                             CALLS_TYPE_CALL_WINDOW, "call_stack"));
  GtkWidget *page = gtk_stack_get_visible_child (stack);
  GtkGrid *grid = GTK_GRID (gtk_widget_get_template_child (page, CUI_TYPE_CALL_DISPLAY, "gsm_controls"));
  GtkWidget *button = gtk_grid_get_child_at (grid, 0, 0);
  GtkLabel *label = GTK_LABEL (gtk_grid_get_child_at (grid, 0, 1));

  gtk_test_widget_wait_for_draw (GTK_WIDGET (window));
  g_assert_true (GTK_IS_BUTTON (button));
  assert_button_icon (button);
  g_assert_true (gtk_widget_get_mapped (button));
  g_assert_cmpstr (gtk_label_get_text (label), ==, text);
  g_assert_cmpint (gtk_widget_is_sensitive (button), ==, available);
  return button;
}

static void
count_switch (CallsMMCall *call, unsigned *requests)
{
  (*requests)++;
}

static void
cellular_switch (void)
{
  CallsManager *manager = calls_manager_get_default ();
  CallsCallWindow *window = calls_call_window_new (app);
  g_autoptr (MMCall) a = g_object_new (MM_TYPE_CALL, "g-object-path", "/org/freedesktop/ModemManager1/Call/1", NULL);
  g_autoptr (MMCall) b = g_object_new (MM_TYPE_CALL, "g-object-path", "/org/freedesktop/ModemManager1/Call/2", NULL);
  g_autoptr (CallsCall) first = NULL;
  g_autoptr (CallsCall) second = NULL;
  g_autoptr (CallsUiCallData) ui_a = NULL;
  g_autoptr (CallsUiCallData) ui_b = NULL;
  unsigned first_requests = 0, second_requests = 0;

  gtk_window_set_default_size (GTK_WINDOW (window), 540, 980);
  gtk_window_set_decorated (GTK_WINDOW (window), FALSE);
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (a), "Direction", g_variant_new_int32 (MM_CALL_DIRECTION_OUTGOING));
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (b), "Direction", g_variant_new_int32 (MM_CALL_DIRECTION_INCOMING));
  set_modem_state (a, MM_CALL_STATE_ACTIVE);
  set_modem_state (b, MM_CALL_STATE_WAITING);
  first = CALLS_CALL (calls_mm_call_new (a));
  second = CALLS_CALL (calls_mm_call_new (b));
  g_signal_connect (first, "hold-and-accept", G_CALLBACK (count_switch), &first_requests);
  g_signal_connect (second, "hold-and-accept", G_CALLBACK (count_switch), &second_requests);
  ui_a = calls_ui_call_data_new (first, "fixture");
  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  g_signal_emit_by_name (manager, "ui-call-added", ui_a);
  g_test_assert_expected_messages ();
  assert_switch (window, "Hold", FALSE);

  ui_b = calls_ui_call_data_new (second, "fixture");
  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  g_signal_emit_by_name (manager, "ui-call-added", ui_b);
  while (!calls_ui_call_data_get_ui_active (ui_b))
    g_main_context_iteration (NULL, TRUE);
  g_test_assert_expected_messages ();
  assert_display (window, ui_b);
  cui_call_accept (CUI_CALL (ui_b));
  g_assert_cmpuint (second_requests, ==, 1);

  /* The modem reports the waiting call active before holding the first. */
  set_modem_state (b, MM_CALL_STATE_ACTIVE);
  assert_switch (window, "Hold", FALSE);
  set_modem_state (a, MM_CALL_STATE_HELD);
  assert_display (window, ui_b);
  g_signal_emit_by_name (assert_switch (window, "Swap", TRUE), "clicked");
  g_assert_cmpuint (first_requests, ==, 1);
  set_modem_state (b, MM_CALL_STATE_HELD);
  assert_switch (window, "Hold", FALSE);
  set_modem_state (a, MM_CALL_STATE_ACTIVE);
  assert_display (window, ui_a);
  g_signal_emit_by_name (assert_switch (window, "Swap", TRUE), "clicked");
  g_assert_cmpuint (second_requests, ==, 2);

  set_modem_state (a, MM_CALL_STATE_TERMINATED);
  g_signal_emit_by_name (manager, "ui-call-removed", ui_a);
  assert_display (window, ui_b);
  g_signal_emit_by_name (assert_switch (window, "Resume", TRUE), "clicked");
  g_assert_cmpuint (second_requests, ==, 3);
  set_modem_state (b, MM_CALL_STATE_ACTIVE);
  assert_switch (window, "Hold", FALSE);
  set_modem_state (b, MM_CALL_STATE_TERMINATED);
  g_signal_emit_by_name (manager, "ui-call-removed", ui_b);
  gtk_window_destroy (GTK_WINDOW (window));
}

static GtkWidget *
assert_more (CallsCallWindow *window, const char *text, gboolean available)
{
  GtkStack *stack = GTK_STACK (gtk_widget_get_template_child (GTK_WIDGET (window),
                                                             CALLS_TYPE_CALL_WINDOW, "call_stack"));
  GtkWidget *page = gtk_stack_get_visible_child (stack);
  GtkWidget *button = GTK_WIDGET (gtk_widget_get_template_child (page, CUI_TYPE_CALL_DISPLAY, "add_call"));
  GtkLabel *label = GTK_LABEL (gtk_widget_get_template_child (page, CUI_TYPE_CALL_DISPLAY, "add_label"));

  gtk_test_widget_wait_for_draw (GTK_WIDGET (window));
  g_assert_true (GTK_IS_BUTTON (button));
  assert_button_icon (button);
  g_assert_true (gtk_widget_get_mapped (button));
  g_assert_cmpstr (gtk_label_get_text (label), ==, text);
  g_assert_cmpint (gtk_widget_is_sensitive (button), ==, available);
  return button;
}

static GtkWidget *
find_widget (GtkWidget *root, GType type, const char *label)
{
  if (g_type_is_a (G_OBJECT_TYPE (root), type) &&
      (!label || !g_strcmp0 (gtk_button_get_label (GTK_BUTTON (root)), label)))
    return root;
  for (GtkWidget *child = gtk_widget_get_first_child (root); child;
       child = gtk_widget_get_next_sibling (child)) {
    GtkWidget *match = find_widget (child, type, label);
    if (match)
      return match;
  }
  return NULL;
}

static guint
fake_controls (CallsCall *call, guint *flags)
{
  return *flags;
}

static guint requested;
static CallsCall *recipient;

static gboolean
fake_request (CallsCall *call, guint op, const char *number, gpointer data)
{
  if (op == CALLS_CONTROL_ADD)
    g_assert_cmpstr (number, ==, "+12025550123");
  requested = op;
  recipient = call;
  return TRUE;
}

static void
press (GtkWidget *button)
{
  g_assert_true (GTK_IS_BUTTON (button));
  g_assert_true (gtk_widget_is_sensitive (button));
  g_signal_emit_by_name (button, "clicked");
}

static void
conference_controls (void)
{
  CallsManager *manager = calls_manager_get_default ();
  CallsCallWindow *window = calls_call_window_new (app);
  GtkStack *pages = GTK_STACK (gtk_widget_get_template_child (GTK_WIDGET (window),
                                                              CALLS_TYPE_CALL_WINDOW, "main_stack"));
  g_autoptr (MMCall) a = g_object_new (MM_TYPE_CALL, "g-object-path", "/org/freedesktop/ModemManager1/Call/1", NULL);
  g_autoptr (MMCall) b = g_object_new (MM_TYPE_CALL, "g-object-path", "/org/freedesktop/ModemManager1/Call/2", NULL);
  g_autoptr (CallsCall) first = NULL, second = NULL;
  g_autoptr (CallsUiCallData) ui_a = NULL, ui_b = NULL;
  guint one = CALLS_CONTROL_HOLD | CALLS_CONTROL_ADD, two = 0;
  GtkWidget *panel, *pad;

  gtk_window_set_default_size (GTK_WINDOW (window), 360, 700);
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (a), "Direction", g_variant_new_int32 (MM_CALL_DIRECTION_OUTGOING));
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (b), "Direction", g_variant_new_int32 (MM_CALL_DIRECTION_OUTGOING));
  set_modem_state (a, MM_CALL_STATE_ACTIVE);
  set_modem_state (b, MM_CALL_STATE_DIALING);
  first = CALLS_CALL (calls_mm_call_new (a));
  second = CALLS_CALL (calls_mm_call_new (b));
  g_signal_connect (first, "available-controls", G_CALLBACK (fake_controls), &one);
  g_signal_connect (second, "available-controls", G_CALLBACK (fake_controls), &two);
  g_signal_connect (first, "request-control", G_CALLBACK (fake_request), NULL);
  g_signal_connect (second, "request-control", G_CALLBACK (fake_request), NULL);
  ui_a = calls_ui_call_data_new (first, "fixture");
  ui_b = calls_ui_call_data_new (second, "fixture");
  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  g_signal_emit_by_name (manager, "ui-call-added", ui_a);
  g_test_assert_expected_messages ();
  press (assert_switch (window, "Hold", TRUE));
  g_assert_cmpuint (requested, ==, CALLS_CONTROL_HOLD);
  one = CALLS_CONTROL_RESUME | CALLS_CONTROL_ADD;
  set_modem_state (a, MM_CALL_STATE_HELD);
  press (assert_switch (window, "Resume", TRUE));
  g_assert_cmpuint (requested, ==, CALLS_CONTROL_RESUME);
  one = CALLS_CONTROL_HOLD | CALLS_CONTROL_ADD;
  set_modem_state (a, MM_CALL_STATE_ACTIVE);
  requested = 0;
  press (assert_more (window, "Add Call", TRUE));
  panel = gtk_stack_get_visible_child (pages);
  pad = find_widget (panel, CUI_TYPE_DIALPAD, NULL);
  g_assert_nonnull (pad);
  gtk_stack_set_visible_child_name (GTK_STACK (gtk_widget_get_ancestor (pad, GTK_TYPE_STACK)), "contacts");
  gtk_test_widget_wait_for_draw (GTK_WIDGET (window));
  press (find_widget (GTK_WIDGET (window), GTK_TYPE_BUTTON, "Back to Call"));
  g_assert_cmpuint (requested, ==, 0);
  assert_display (window, ui_a);
  press (assert_more (window, "Add Call", TRUE));
  one = 0; /* A waiting call has arrived before its UI delay. */
  g_signal_emit_by_name (first, "controls-changed");
  assert_display (window, ui_a);
  assert_more (window, "Add Call", FALSE);
  one = CALLS_CONTROL_ADD;
  g_signal_emit_by_name (first, "controls-changed");
  press (assert_more (window, "Add Call", TRUE));
  pad = find_widget (gtk_stack_get_visible_child (pages), CUI_TYPE_DIALPAD, NULL);
  g_signal_emit_by_name (pad, "dialed", "+12025550123");
  g_assert_cmpuint (requested, ==, CALLS_CONTROL_ADD);
  assert_display (window, ui_a);
  one = 0;
  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  g_signal_emit_by_name (manager, "ui-call-added", ui_b);
  g_test_assert_expected_messages ();
  assert_more (window, "Add Call", FALSE);
  set_modem_state (a, MM_CALL_STATE_HELD);
  one = CALLS_CONTROL_MERGE;
  set_modem_state (b, MM_CALL_STATE_ACTIVE);
  press (assert_more (window, "Merge", TRUE));
  g_assert_cmpuint (requested, ==, CALLS_CONTROL_ADD);
  press (find_widget (gtk_stack_get_visible_child (pages), GTK_TYPE_BUTTON, "Merge Calls"));
  g_assert_cmpuint (requested, ==, CALLS_CONTROL_MERGE);
  g_assert_true (recipient == first);
  one = two = CALLS_CONTROL_GROUP | CALLS_CONTROL_SPLIT | CALLS_CONTROL_END;
  set_modem_state (a, MM_CALL_STATE_ACTIVE);
  press (assert_more (window, "Manage", TRUE));
  panel = gtk_stack_get_visible_child (pages);
  press (find_widget (panel, GTK_TYPE_BUTTON, "Separate"));
  g_assert_cmpuint (requested, ==, CALLS_CONTROL_SPLIT);
  g_assert_true (recipient == first);
  press (assert_more (window, "Manage", TRUE));
  panel = gtk_stack_get_visible_child (pages);
  press (find_widget (panel, GTK_TYPE_BUTTON, "End Call"));
  g_assert_cmpuint (requested, ==, CALLS_CONTROL_END);
  g_assert_true (recipient == first);
  press (assert_more (window, "Manage", TRUE));
  one = CALLS_CONTROL_HOLD | CALLS_CONTROL_ADD;
  two = 0;
  set_modem_state (b, MM_CALL_STATE_TERMINATED);
  g_signal_emit_by_name (manager, "ui-call-removed", ui_b);
  assert_display (window, ui_a);
  assert_more (window, "Add Call", TRUE);
  set_modem_state (a, MM_CALL_STATE_TERMINATED);
  g_signal_emit_by_name (manager, "ui-call-removed", ui_a);
  gtk_window_destroy (GTK_WINDOW (window));
}

int
main (int argc, char **argv)
{
  g_autoptr (GError) error = NULL;
  int result;
  gtk_test_init (&argc, &argv, NULL);
  adw_init ();
  cui_init (FALSE);
  app = gtk_application_new (NULL, G_APPLICATION_NON_UNIQUE);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, &error));
  g_assert_no_error (error);
  g_test_add_data_func ("/calls/waiting/early-hangup", GINT_TO_POINTER (EARLY_HANGUP),
                        waiting_call);
  g_test_add_data_func ("/calls/waiting/decline", GINT_TO_POINTER (DECLINE), waiting_call);
  g_test_add_data_func ("/calls/waiting/modem-rejection", GINT_TO_POINTER (MODEM_WAITING),
                        waiting_call);
  g_test_add_data_func ("/calls/waiting/origin-lost", GINT_TO_POINTER (ORIGIN_LOST),
                        waiting_call);
  g_test_add_data_func ("/calls/waiting/answer", GINT_TO_POINTER (ANSWER), waiting_call);
  g_test_add_data_func ("/calls/waiting/first-ended", GINT_TO_POINTER (BACKGROUND_REMOVED),
                        waiting_call);
  g_test_add_data_func ("/calls/waiting/same-caller", GINT_TO_POINTER (SAME_CALLER), waiting_call);
  g_test_add_func ("/calls/waiting/cellular-switch", cellular_switch);
  g_test_add_func ("/calls/conference/controls", conference_controls);
  result = g_test_run ();
  g_object_unref (app);
  return result;
}
