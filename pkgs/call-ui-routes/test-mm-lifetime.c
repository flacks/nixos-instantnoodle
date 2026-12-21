/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Use the real MM origin and call implementations without a radio service.
 * Construction alone is bypassed for the origin: these checks exercise the
 * lifetime of calls/proxies retained after their owning objects disappear.
 */
#include <gsound.h>
#include <stdarg.h>
#include <string.h>

/* Keep the real provider, call wrappers and proxy cache. Only replace
 * playback, so the suite never needs hardware or makes sound. */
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

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/mm/lifetime/retained-call", retained_call_after_origin);
  g_test_add_func ("/mm/lifetime/retired-call", retired_call_with_live_origin);
  g_test_add_func ("/mm/lifetime/retained-proxy", retained_proxy_after_call);
  g_test_add_func ("/mm/ringback/outgoing", outgoing_ringback);
  g_test_add_func ("/mm/ringback/removal", ringback_removal);
  return g_test_run ();
}
