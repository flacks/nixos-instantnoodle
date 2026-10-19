/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Use the real MM origin and call implementations without a radio service.
 * Construction alone is bypassed for the origin: these checks exercise the
 * lifetime of calls/proxies retained after their owning objects disappear.
 */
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


int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/mm/lifetime/retained-call", retained_call_after_origin);
  g_test_add_func ("/mm/lifetime/retired-call", retired_call_with_live_origin);
  g_test_add_func ("/mm/lifetime/retained-proxy", retained_proxy_after_call);
  return g_test_run ();
}
