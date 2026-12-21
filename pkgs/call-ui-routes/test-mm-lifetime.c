/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Use the real MM origin and call implementations without a radio service.
 * Construction alone is bypassed for the origin: these checks exercise the
 * lifetime of calls/proxies retained after their owning objects disappear.
 */
#include <gsound.h>
#include <stdarg.h>
#include <string.h>

/* Keep the real provider, call wrappers and proxy cache. Only replace
 * playback and the modem switch request to keep the test offline. */
static guint tones;
static GCancellable *playing;

static GSoundContext *
test_context (GCancellable *cancel, GError **error)
{
  return (GSoundContext *) g_object_new (G_TYPE_OBJECT, NULL);
}

static gboolean
test_play (GSoundContext *context, GCancellable *cancel, GError **error, ...)
{
  const char *key;
  gboolean event = FALSE, phone = FALSE;
  va_list args;

  va_start (args, error);
  while ((key = va_arg (args, const char *))) {
    const char *value = va_arg (args, const char *);

    if (!strcmp (key, GSOUND_ATTR_EVENT_ID))
      event = !strcmp (value, "phone-outgoing-calling");
    if (!strcmp (key, GSOUND_ATTR_MEDIA_ROLE))
      phone = !strcmp (value, "phone");
  }
  va_end (args);
  g_assert_true (event && phone);
  if (playing)
    g_assert_true (g_cancellable_is_cancelled (playing));
  g_assert_false (g_cancellable_is_cancelled (cancel));
  g_set_object (&playing, cancel);
  tones++;
  return TRUE;
}

#include <libmm-glib.h>

static GTask *request;
static guint switches;

static void
test_switch (MMModemVoice *voice, GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
  g_assert_null (request);
  switches++;
  request = g_task_new (voice, cancel, cb, data);
}

static gboolean
test_finish (MMModemVoice *voice, GAsyncResult *result, GError **error)
{
  g_assert_true (g_task_is_valid (result, voice));
  return g_task_propagate_boolean (G_TASK (result), error);
}

/* Intercept outgoing methods at the transport boundary. */
static char *last_method;
static gboolean last_hold;

static void
test_control (GDBusProxy *proxy, const char *method, GVariant *args, GDBusCallFlags flags,
              int timeout, GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
  g_assert_null (request);
  g_assert_true (MM_IS_CALL (proxy));
  g_assert_cmpuint (flags, ==, G_DBUS_CALL_FLAGS_NO_AUTO_START);
  last_method = g_strdup (method);
  if (!strcmp (method, "SetHeld")) {
    g_variant_get (args, "(b)", &last_hold);
    g_variant_unref (g_variant_ref_sink (args));
  } else {
    g_assert_null (args);
  }
  request = g_task_new (proxy, cancel, cb, data);
}

static void
test_create (MMModemVoice *voice, MMCallProperties *props, GCancellable *cancel,
             GAsyncReadyCallback cb, gpointer data)
{
  g_assert_null (request);
  g_assert_cmpstr (mm_call_properties_get_number (props), ==, "+12025550123");
  request = g_task_new (voice, cancel, cb, data);
}

#define g_dbus_proxy_call test_control
#define g_dbus_proxy_call_finish(obj,res,err) g_task_propagate_pointer (G_TASK (res), err)
#define mm_modem_voice_create_call test_create
#define mm_modem_voice_create_call_finish(obj,res,err) g_task_propagate_pointer (G_TASK (res), err)

#define mm_modem_voice_hold_and_accept test_switch
#define mm_modem_voice_hold_and_accept_finish test_finish
#define gsound_context_new test_context
#define gsound_context_play_simple test_play
#include "../plugins/provider/mm/calls-mm-origin.c"

static CallsMMOrigin *
new_origin (void)
{
  GObjectClass *klass = g_type_class_ref (CALLS_TYPE_MM_ORIGIN);
  g_autoptr (MMObject) modem = g_object_new (MM_TYPE_OBJECT,
                                           "g-object-path", "/org/freedesktop/ModemManager1/Modem/1",
                                           NULL);
  void (*saved) (GObject *) = klass->constructed;
  CallsMMOrigin *origin;

  klass->constructed = G_OBJECT_CLASS (calls_mm_origin_parent_class)->constructed;
  origin = g_object_new (CALLS_TYPE_MM_ORIGIN, "mm-object", modem, NULL);
  klass->constructed = saved;
  g_type_class_unref (klass);
  return origin;
}


static MMCall *
new_proxy (void)
{
  return g_object_new (MM_TYPE_CALL,
                       "g-object-path", "/org/freedesktop/ModemManager1/Call/1",
                       NULL);
}


static void
retained_call_after_origin (void)
{
  CallsMMOrigin *origin = new_origin ();
  gpointer weak_origin = origin;
  g_autoptr (MMCall) proxy = new_proxy ();
  g_autoptr (CallsMMCall) call = NULL;

  add_call (origin, proxy);
  call = g_object_ref (g_hash_table_lookup (origin->calls, mm_call_get_path (proxy)));
  g_object_add_weak_pointer (G_OBJECT (origin), &weak_origin);
  g_object_unref (origin);
  g_assert_null (weak_origin);

  /* The call can outlive modem removal while its UI is still open. */
  calls_call_set_state (CALLS_CALL (call), CALLS_CALL_STATE_ACTIVE);
  calls_call_set_state (CALLS_CALL (call), CALLS_CALL_STATE_DISCONNECTED);
}


static void
retired_call_with_live_origin (void)
{
  g_autoptr (CallsMMOrigin) origin = new_origin ();
  g_autoptr (MMCall) proxy = new_proxy ();
  g_autoptr (CallsMMCall) call = NULL;

  add_call (origin, proxy);
  call = g_object_ref (g_hash_table_lookup (origin->calls, mm_call_get_path (proxy)));
  remove_calls (origin, "Modem removed");

  /* A late state notification must not delete a retired call again. */
  calls_call_set_state (CALLS_CALL (call), CALLS_CALL_STATE_DISCONNECTED);
}


static void
retained_proxy_after_call (void)
{
  g_autoptr (MMCall) proxy = new_proxy ();
  CallsMMCall *call = calls_mm_call_new (proxy);
  gpointer weak_call = call;

  g_object_add_weak_pointer (G_OBJECT (call), &weak_call);
  g_object_unref (call);
  g_assert_null (weak_call);

  /* MM's proxy survives the application-side call when calls are refreshed. */
  g_object_notify (G_OBJECT (proxy), "number");
  g_signal_emit_by_name (proxy, "state-changed", MM_CALL_STATE_UNKNOWN,
                         MM_CALL_STATE_ACTIVE, MM_CALL_STATE_REASON_ACCEPTED);
}


static void
set_source (MMCall *proxy, GVariant *value)
{
  GVariantBuilder changes;
  const char *invalid[] = { value ? NULL : "LocalRingback", NULL };

  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (proxy), "LocalRingback", value);
  g_variant_builder_init (&changes, G_VARIANT_TYPE_VARDICT);
  if (value)
    g_variant_builder_add (&changes, "{sv}", "LocalRingback", value);
  g_autoptr (GVariant) props = g_variant_ref_sink (g_variant_builder_end (&changes));
  g_signal_emit_by_name (proxy, "g-properties-changed", props, invalid);
}

static void
outgoing_ringback (void)
{
  g_autoptr (CallsMMOrigin) origin = new_origin ();
  g_autoptr (MMCall) proxy = new_proxy ();
  GDBusProxy *dbus = G_DBUS_PROXY (proxy);

  tones = 0;
  g_dbus_proxy_set_cached_property (dbus, "Direction", g_variant_new_int32 (MM_CALL_DIRECTION_OUTGOING));
  g_dbus_proxy_set_cached_property (dbus, "State", g_variant_new_int32 (MM_CALL_STATE_DIALING));
  add_call (origin, proxy);
  set_source (proxy, g_variant_new_boolean (TRUE));
  g_assert_cmpuint (tones, ==, 0);
  set_source (proxy, NULL);
  g_signal_emit_by_name (proxy, "state-changed", MM_CALL_STATE_DIALING,
                         MM_CALL_STATE_RINGING_OUT, MM_CALL_STATE_REASON_UNKNOWN);
  g_dbus_proxy_set_cached_property (dbus, "State", g_variant_new_int32 (MM_CALL_STATE_RINGING_OUT));
  set_source (proxy, g_variant_new_boolean (FALSE));
  set_source (proxy, g_variant_new_string ("true"));
  g_assert_cmpuint (tones, ==, 0);
  for (int i = 0; i < 5; i++)
    set_source (proxy, g_variant_new_boolean (TRUE));
  g_assert_cmpuint (tones, ==, 1);
  g_assert_cmpuint (origin->ringback_id, >, 0);
  g_assert_true (play_ringback (origin));
  g_assert_cmpuint (tones, ==, 2);
  set_source (proxy, g_variant_new_boolean (FALSE));
  g_assert_true (g_cancellable_is_cancelled (playing));
  g_assert_cmpuint (origin->ringback_id, ==, 0);
  set_source (proxy, g_variant_new_boolean (TRUE));
  set_source (proxy, NULL);
  g_assert_true (g_cancellable_is_cancelled (playing));
  set_source (proxy, g_variant_new_boolean (TRUE));
  g_assert_cmpuint (tones, ==, 4);

  /* The answer signal can beat the property update. */
  g_signal_emit_by_name (proxy, "state-changed", MM_CALL_STATE_RINGING_OUT,
                         MM_CALL_STATE_ACTIVE, MM_CALL_STATE_REASON_ACCEPTED);
  g_assert_true (g_cancellable_is_cancelled (playing));
  g_assert_cmpuint (origin->ringback_id, ==, 0);
  set_source (proxy, g_variant_new_boolean (TRUE));
  g_assert_cmpuint (tones, ==, 4);
  g_clear_object (&playing);
}

static void
ringback_removal (void)
{
  g_autoptr (CallsMMOrigin) origin = new_origin ();
  g_autoptr (MMCall) proxy = new_proxy ();
  GDBusProxy *dbus = G_DBUS_PROXY (proxy);

  tones = 0;
  g_dbus_proxy_set_cached_property (dbus, "Direction", g_variant_new_int32 (MM_CALL_DIRECTION_INCOMING));
  g_dbus_proxy_set_cached_property (dbus, "State", g_variant_new_int32 (MM_CALL_STATE_RINGING_OUT));
  set_source (proxy, g_variant_new_boolean (TRUE));
  add_call (origin, proxy);
  g_assert_cmpuint (tones, ==, 0);
  g_dbus_proxy_set_cached_property (dbus, "Direction", g_variant_new_int32 (MM_CALL_DIRECTION_OUTGOING));
  set_source (proxy, g_variant_new_boolean (TRUE));
  g_assert_cmpuint (tones, ==, 1);
  guint timer = origin->ringback_id;
  remove_calls (origin, "Modem removed");
  g_assert_true (g_cancellable_is_cancelled (playing));
  g_assert_null (g_main_context_find_source_by_id (NULL, timer));
  set_source (proxy, g_variant_new_boolean (TRUE));
  g_assert_cmpuint (tones, ==, 1);
  g_clear_object (&origin);
  set_source (proxy, NULL);
  g_clear_object (&playing);
}

static void
set_proxy_state (MMCall *call, MMCallState state)
{
  MMCallState before = mm_call_get_state (call);
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (call), "State", g_variant_new_int32 (state));
  g_signal_emit_by_name (call, "state-changed", before, state, MM_CALL_STATE_REASON_UNKNOWN);
}

static void
complete_switch (CallsMMOrigin *origin, gboolean success)
{
  g_assert_nonnull (request);
  if (success)
    g_task_return_boolean (request, TRUE);
  else
    g_task_return_new_error (request, G_IO_ERROR, G_IO_ERROR_FAILED, "Network refused");
  g_clear_object (&request);
  while (origin->switching)
    g_main_context_iteration (NULL, TRUE);
}

static void
answer_waiting (void)
{
  g_autoptr (CallsMMOrigin) origin = new_origin ();
  g_autoptr (MMCall) first = new_proxy ();
  g_autoptr (MMCall) second = g_object_new (MM_TYPE_CALL,
                                           "g-object-path", "/org/freedesktop/ModemManager1/Call/2",
                                           NULL);
  g_autoptr (CallsCall) active = NULL;
  g_autoptr (CallsCall) incoming = NULL;

  origin->voice = g_object_new (MM_TYPE_MODEM_VOICE, "g-object-path",
                                "/org/freedesktop/ModemManager1/Modem/1", NULL);
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (second), "Direction",
                                    g_variant_new_int32 (MM_CALL_DIRECTION_INCOMING));
  set_proxy_state (first, MM_CALL_STATE_ACTIVE);
  set_proxy_state (second, MM_CALL_STATE_WAITING);
  add_call (origin, first);
  add_call (origin, second);
  active = g_object_ref (g_hash_table_lookup (origin->calls, mm_call_get_path (first)));
  incoming = g_object_ref (g_hash_table_lookup (origin->calls, mm_call_get_path (second)));
  g_assert_cmpuint (switches, ==, 0);
  g_assert_cmpint (calls_call_get_state (incoming), ==, CALLS_CALL_STATE_INCOMING);
  calls_call_answer (incoming);
  calls_call_answer (incoming);
  g_assert_cmpuint (switches, ==, 1);
  complete_switch (origin, FALSE);
  g_assert_cmpint (calls_call_get_state (active), ==, CALLS_CALL_STATE_ACTIVE);
  calls_call_answer (incoming);
  g_assert_cmpuint (switches, ==, 2);
  set_proxy_state (first, MM_CALL_STATE_HELD);
  set_proxy_state (second, MM_CALL_STATE_ACTIVE);
  complete_switch (origin, TRUE);
  calls_call_answer (active);
  g_assert_cmpuint (switches, ==, 3);
  complete_switch (origin, TRUE);
  set_proxy_state (second, MM_CALL_STATE_WAITING);
  calls_call_answer (active); /* Cannot swap if that could accept a third party. */
  g_assert_cmpuint (switches, ==, 3);
  remove_calls (origin, "Modem removed");
  calls_call_answer (incoming);
  g_assert_cmpuint (switches, ==, 3);
}

static void
finish_control (CallsMMOrigin *origin, MMCall *target, const char *method, gboolean success)
{
  g_assert_nonnull (request);
  g_assert_true (g_task_get_source_object (request) == target);
  g_assert_cmpstr (last_method, ==, method);
  g_clear_pointer (&last_method, g_free);
  if (success)
    g_task_return_pointer (request, g_variant_ref_sink (g_variant_new ("()")), (GDestroyNotify) g_variant_unref);
  else
    g_task_return_new_error (request, G_IO_ERROR, G_IO_ERROR_FAILED, "Network refused");
  g_clear_object (&request);
  while (origin->switching)
    g_main_context_iteration (NULL, TRUE);
}

static void
second_ringback (void)
{
  g_autoptr (CallsMMOrigin) origin = new_origin ();
  g_autoptr (MMCall) first = new_proxy ();
  g_autoptr (MMCall) second = g_object_new (MM_TYPE_CALL, "g-object-path",
                                           "/org/freedesktop/ModemManager1/Call/2", NULL);

  tones = 0;
  set_proxy_state (first, MM_CALL_STATE_ACTIVE);
  add_call (origin, first);
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (second), "Direction",
                                    g_variant_new_int32 (MM_CALL_DIRECTION_OUTGOING));
  set_proxy_state (second, MM_CALL_STATE_RINGING_OUT);
  set_source (second, g_variant_new_boolean (TRUE));
  add_call (origin, second);
  g_assert_cmpuint (tones, ==, 0);
  set_proxy_state (first, MM_CALL_STATE_HELD);
  g_assert_cmpuint (tones, ==, 1);
  set_proxy_state (second, MM_CALL_STATE_ACTIVE);
  g_assert_true (g_cancellable_is_cancelled (playing));
  g_clear_object (&playing);
}

static void
set_inactive (MMCall *call, GVariant *value)
{
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (call), "InactiveSecondCallAudio", value);
  /* Trigger a refresh, including after the optional property is removed. */
  set_source (call, g_variant_new_boolean (FALSE));
}

static void
delayed_second_ringback (void)
{
  g_autoptr (CallsMMOrigin) origin = new_origin ();
  g_autoptr (MMCall) first = new_proxy ();
  g_autoptr (MMCall) second = g_object_new (MM_TYPE_CALL, "g-object-path",
                                           "/org/freedesktop/ModemManager1/Call/2", NULL);
  guint timer;
  GSource *source;

  tones = 0;
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (second), "Direction",
                                    g_variant_new_int32 (MM_CALL_DIRECTION_OUTGOING));
  set_proxy_state (second, MM_CALL_STATE_RINGING_OUT);
  set_inactive (second, g_variant_new_boolean (TRUE));
  add_call (origin, second);
  g_assert_cmpuint (origin->ringback_wait_id, ==, 0);
  set_proxy_state (first, MM_CALL_STATE_ACTIVE);
  add_call (origin, first);
  g_assert_cmpuint (origin->ringback_wait_id, ==, 0);
  set_proxy_state (first, MM_CALL_STATE_HELD);
  timer = origin->ringback_wait_id;
  g_assert_cmpuint (timer, >, 0);
  set_inactive (second, g_variant_new_boolean (TRUE));
  g_assert_cmpuint (timer, ==, origin->ringback_wait_id);
  g_assert_cmpuint (tones, ==, 0);
  set_inactive (second, g_variant_new_boolean (FALSE));
  g_assert_null (g_main_context_find_source_by_id (NULL, timer));
  set_inactive (second, g_variant_new_string ("true"));
  g_assert_cmpuint (origin->ringback_wait_id, ==, 0);

  /* A late network audio update can invalidate the cache before dispatch. */
  set_inactive (second, g_variant_new_boolean (TRUE));
  source = g_main_context_find_source_by_id (NULL, origin->ringback_wait_id);
  g_assert_nonnull (source);
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (second), "InactiveSecondCallAudio", NULL);
  g_source_set_ready_time (source, 0);
  while (g_main_context_iteration (NULL, FALSE));
  g_assert_cmpuint (tones, ==, 0);
  g_assert_cmpuint (origin->ringback_wait_id, ==, 0);

  set_inactive (second, g_variant_new_boolean (TRUE));
  source = g_main_context_find_source_by_id (NULL, origin->ringback_wait_id);
  g_assert_nonnull (source);
  g_source_set_ready_time (source, 0);
  while (g_main_context_iteration (NULL, FALSE));
  g_assert_cmpuint (tones, ==, 1);
  g_assert_cmpuint (origin->ringback_id, >, 0);
  set_inactive (second, g_variant_new_boolean (TRUE));
  g_assert_cmpuint (tones, ==, 1);
  set_inactive (second, NULL);
  g_assert_true (g_cancellable_is_cancelled (playing));
  g_assert_cmpuint (origin->ringback_id, ==, 0);
  set_inactive (second, g_variant_new_boolean (TRUE));
  set_source (second, g_variant_new_boolean (TRUE));
  g_assert_cmpuint (tones, ==, 2);
  g_assert_cmpuint (origin->ringback_wait_id, ==, 0);
  set_proxy_state (second, MM_CALL_STATE_ACTIVE);
  g_assert_true (g_cancellable_is_cancelled (playing));
  g_clear_object (&playing);
  set_proxy_state (second, MM_CALL_STATE_RINGING_OUT);
  set_inactive (second, g_variant_new_boolean (TRUE));
  timer = origin->ringback_wait_id;
  g_assert_cmpuint (timer, >, 0);
  set_proxy_state (second, MM_CALL_STATE_ACTIVE);
  g_assert_null (g_main_context_find_source_by_id (NULL, timer));
  set_proxy_state (second, MM_CALL_STATE_RINGING_OUT);
  timer = origin->ringback_wait_id;
  g_assert_cmpuint (timer, >, 0);
  remove_calls (origin, "modem removed");
  g_assert_null (g_main_context_find_source_by_id (NULL, timer));
  g_clear_object (&playing);
}


static void
conference_transport (void)
{
  g_autoptr (CallsMMOrigin) origin = new_origin ();
  g_autoptr (MMCall) first = new_proxy ();
  g_autoptr (MMCall) second = g_object_new (MM_TYPE_CALL, "g-object-path",
                                           "/org/freedesktop/ModemManager1/Call/2", NULL);
  g_autoptr (CallsMMCall) a = NULL;
  CallsMMCall *b;
  const char *dest = "+12025550123";
  const char *invalid[] = { "", "+", "112", "911", "123", "*21#", "12x45", "1234567890123456",
                            "+12025550123,1234", "+12025550123;123", "12345" };

  origin->voice = g_object_new (MM_TYPE_MODEM_VOICE, "g-object-path",
                                "/org/freedesktop/ModemManager1/Modem/1", NULL);
  origin->emergency_numbers = g_strsplit ("112,12345", ",", -1);
  set_proxy_state (first, MM_CALL_STATE_ACTIVE);
  add_call (origin, first);
  a = g_object_ref (g_hash_table_lookup (origin->calls, mm_call_get_path (first)));
  g_assert_false (control_request (a, CALLS_CONTROL_HOLD, NULL, origin));
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (first), "CanSetHeld", g_variant_new_boolean (TRUE));
  g_assert_true (control_request (a, CALLS_CONTROL_HOLD, NULL, origin));
  g_assert_true (last_hold);
  g_assert_false (control_request (a, CALLS_CONTROL_ADD, dest, origin));
  g_assert_false (control_request (a, CALLS_CONTROL_HOLD, NULL, origin));
  finish_control (origin, first, "SetHeld", FALSE);
  g_assert_true (control_request (a, CALLS_CONTROL_HOLD, NULL, origin));
  finish_control (origin, first, "SetHeld", TRUE);
  g_assert_cmpint (calls_call_get_state (CALLS_CALL (a)), ==, CALLS_CALL_STATE_ACTIVE);
  set_proxy_state (first, MM_CALL_STATE_HELD);
  g_assert_true (control_request (a, CALLS_CONTROL_RESUME, NULL, origin));
  g_assert_false (last_hold);
  finish_control (origin, first, "SetHeld", TRUE);
  set_proxy_state (first, MM_CALL_STATE_ACTIVE);

  dial (CALLS_ORIGIN (origin), dest);
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    g_assert_false (control_request (a, CALLS_CONTROL_ADD, invalid[i], origin));
  g_assert_null (request);
  g_assert_true (control_request (a, CALLS_CONTROL_ADD, dest, origin));
  g_assert_false (control_request (a, CALLS_CONTROL_ADD, dest, origin));
  g_task_return_new_error (request, G_IO_ERROR, G_IO_ERROR_FAILED, "Dial rejected");
  g_clear_object (&request);
  while (origin->creating)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (g_hash_table_size (origin->calls), ==, 1);
  g_assert_true (control_request (a, CALLS_CONTROL_ADD, dest, origin));
  set_proxy_state (second, MM_CALL_STATE_DIALING);
  add_call (origin, second); /* signal wins race with async create */
  b = g_hash_table_lookup (origin->calls, mm_call_get_path (second));
  g_task_return_pointer (request, g_object_ref (second), g_object_unref);
  g_clear_object (&request);
  while (origin->creating)
    g_main_context_iteration (NULL, TRUE);
  g_assert_true (b == g_hash_table_lookup (origin->calls, mm_call_get_path (second)));
  g_assert_false (control_request (a, CALLS_CONTROL_ADD, dest, origin));
  set_proxy_state (first, MM_CALL_STATE_HELD);
  set_proxy_state (second, MM_CALL_STATE_WAITING);
  g_assert_false (control_request (a, CALLS_CONTROL_RESUME, NULL, origin));
  g_assert_false (control_request (a, CALLS_CONTROL_MERGE, NULL, origin));
  set_proxy_state (second, MM_CALL_STATE_ACTIVE);
  g_assert_false (control_request (b, CALLS_CONTROL_MERGE, NULL, origin));
  g_assert_true (control_request (a, CALLS_CONTROL_MERGE, NULL, origin));
  finish_control (origin, first, "JoinMultiparty", FALSE);
  g_assert_true (control_request (a, CALLS_CONTROL_MERGE, NULL, origin));
  finish_control (origin, first, "JoinMultiparty", TRUE);
  set_proxy_state (first, MM_CALL_STATE_ACTIVE);
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (first), "Multiparty", g_variant_new_boolean (TRUE));
  g_assert_false (control_request (a, CALLS_CONTROL_SPLIT, NULL, origin));
  g_dbus_proxy_set_cached_property (G_DBUS_PROXY (second), "Multiparty", g_variant_new_boolean (TRUE));
  g_assert_true (control_request (b, CALLS_CONTROL_SPLIT, NULL, origin));
  finish_control (origin, second, "LeaveMultiparty", FALSE);
  g_assert_true (control_request (a, CALLS_CONTROL_END, NULL, origin));
  finish_control (origin, first, "Hangup", FALSE);
  g_assert_true (control_request (b, CALLS_CONTROL_END, NULL, origin));
  remove_calls (origin, "Lost modem");
  finish_control (origin, second, "Hangup", TRUE);
  g_assert_false (control_request (a, CALLS_CONTROL_ADD, dest, origin));
}


int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/mm/lifetime/retained-call", retained_call_after_origin);
  g_test_add_func ("/mm/lifetime/retired-call", retired_call_with_live_origin);
  g_test_add_func ("/mm/lifetime/retained-proxy", retained_proxy_after_call);
  g_test_add_func ("/mm/ringback/outgoing", outgoing_ringback);
  g_test_add_func ("/mm/ringback/removal", ringback_removal);
  g_test_add_func ("/mm/waiting/answer-retry-swap", answer_waiting);
  g_test_add_func ("/mm/conference/transport", conference_transport);
  g_test_add_func ("/mm/conference/ringback", second_ringback);
  g_test_add_func ("/mm/conference/delayed-ringback", delayed_second_ringback);
  return g_test_run ();
}
