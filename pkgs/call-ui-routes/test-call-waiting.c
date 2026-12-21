/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <adwaita.h>
#include <call-ui.h>
#include "calls-call-window.h"
#include "calls-call-selector-item.h"
#include "calls-manager.h"
#include "calls-ui-call-data.h"
#include "mock-call.h"

static GtkApplication *app;

typedef enum {
  DECLINE,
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
  g_autoptr (CallsUiCallData) active = NULL;
  g_autoptr (CallsUiCallData) incoming = NULL;

  if (scenario == SAME_CALLER)
    gtk_window_set_default_size (GTK_WINDOW (window), 480, 360);
  calls_call_set_state (first, CALLS_CALL_STATE_ACTIVE);
  active = calls_ui_call_data_new (first, "fixture");
  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  g_signal_emit_by_name (manager, "ui-call-added", active);
  g_test_assert_expected_messages ();
  assert_display (window, active);

  calls_call_set_state (second, CALLS_CALL_STATE_INCOMING);
  incoming = calls_ui_call_data_new (second, "fixture");
  g_signal_emit_by_name (manager, "ui-call-added", incoming);
  assert_display (window, active);
  g_test_expect_message ("Cui", G_LOG_LEVEL_WARNING, "libcallaudio not initialized");
  while (!calls_ui_call_data_get_ui_active (incoming))
    g_main_context_iteration (NULL, TRUE);
  g_test_assert_expected_messages ();
  assert_display (window, incoming);
  assert_status (window, 1, CUI_CALL_STATE_INCOMING);

  if (scenario == BACKGROUND_REMOVED) {
    calls_call_hang_up (first);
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
  calls_call_hang_up (second);
  if (scenario == ANSWER)
    calls_call_set_state (first, CALLS_CALL_STATE_ACTIVE);
  g_signal_emit_by_name (manager, "ui-call-removed", incoming);
  assert_display (window, active);
  assert_status (window, 0, CUI_CALL_STATE_ACTIVE);
  calls_call_hang_up (first);
  g_signal_emit_by_name (manager, "ui-call-removed", active);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (window)));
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
  g_test_add_data_func ("/calls/waiting/decline", GINT_TO_POINTER (DECLINE), waiting_call);
  g_test_add_data_func ("/calls/waiting/answer", GINT_TO_POINTER (ANSWER), waiting_call);
  g_test_add_data_func ("/calls/waiting/first-ended", GINT_TO_POINTER (BACKGROUND_REMOVED),
                        waiting_call);
  g_test_add_data_func ("/calls/waiting/same-caller", GINT_TO_POINTER (SAME_CALLER), waiting_call);
  result = g_test_run ();
  g_object_unref (app);
  return result;
}
