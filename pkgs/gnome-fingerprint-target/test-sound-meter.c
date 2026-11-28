#include <assert.h>
#include <gtk/gtk.h>
#include <pulse/pulseaudio.h>
#include "gvc-mixer-stream.h"

/* Compositor activation is the only controlled GTK boundary. */
static GtkWindow *focused;
static gboolean fixture_active (GtkWindow *window) { return window == focused; }
#define gtk_window_is_active fixture_active
#include "cc-level-bar.c"
#undef gtk_window_is_active

struct pa_stream {
  gboolean connected;
  pa_stream_request_cb_t read;
  void *read_data;
  pa_stream_notify_cb_t suspended;
};
static guint live_streams, captures, opens, device_index;
static gboolean connect_fails;
static pa_stream *latest;

pa_context *gvc_mixer_stream_get_pa_context (GvcMixerStream *stream) { return (pa_context *) stream; }
guint gvc_mixer_stream_get_index (GvcMixerStream *stream) { return GPOINTER_TO_UINT (g_object_get_data (stream, "index")); }
pa_context *pa_context_ref (pa_context *context) { return (pa_context *) g_object_ref (context); }
void pa_context_unref (pa_context *context) { g_object_unref (context); }
uint32_t pa_context_get_server_protocol_version (const pa_context *context) { return 35; }
pa_context_state_t pa_context_get_state (const pa_context *context)
{ return g_object_get_data (G_OBJECT (context), "failed") ? PA_CONTEXT_FAILED : PA_CONTEXT_READY; }
pa_stream *pa_stream_new_with_proplist (pa_context *context, const char *name,
                                     const pa_sample_spec *spec, const pa_channel_map *map,
                                     pa_proplist *props)
{
  g_assert_cmpstr (name, ==, "Peak detect");
  g_assert_cmpuint (spec->rate, ==, 25);
  live_streams++;
  latest = g_new0 (pa_stream, 1);
  return latest;
}
void pa_stream_set_read_callback (pa_stream *s, pa_stream_request_cb_t cb, void *data)
{ s->read = cb; s->read_data = data; }
void pa_stream_set_suspended_callback (pa_stream *s, pa_stream_notify_cb_t cb, void *data)
{ s->suspended = cb; }
int pa_stream_connect_record (pa_stream *s, const char *device, const pa_buffer_attr *attr, pa_stream_flags_t flags)
{
  if (connect_fails) return -1;
  g_assert_true ((flags & PA_STREAM_PEAK_DETECT) != 0);
  g_assert_false (s->connected);
  s->connected = TRUE; captures++; opens++;
  device_index = atoi (device);
  return 0;
}
int pa_stream_disconnect (pa_stream *s)
{
  g_assert_null (s->read); g_assert_null (s->suspended);
  if (s->connected) { captures--; s->connected = FALSE; }
  return 0;
}
void pa_stream_unref (pa_stream *s) { g_assert_false (s->connected); live_streams--; g_free (s); }
int pa_stream_peek (pa_stream *s, const void **data, size_t *length)
{ static const float value = 0.75; *data = &value; *length = sizeof value; return 0; }
int pa_stream_drop (pa_stream *s) { return 0; }
int pa_stream_is_suspended (const pa_stream *s) { return 0; }

static void drain (void)
{
  for (guint i = 0; i < 20; i++) {
    while (g_main_context_iteration (NULL, FALSE));
    g_usleep (1000);
  }
}
static void focus (GtkWindow *window)
{
  GtkWindow *previous = focused;
  focused = window;
  if (previous) g_object_notify (G_OBJECT (previous), "is-active");
  if (window) g_object_notify (G_OBJECT (window), "is-active");
  drain ();
}
static GvcMixerStream *stream (guint index)
{
  GObject *s = g_object_new (G_TYPE_OBJECT, NULL);
  g_object_set_data (s, "index", GUINT_TO_POINTER (index));
  return s;
}

static void visibility_lifecycle (void)
{
  GtkWindow *window = GTK_WINDOW (gtk_window_new ());
  GtkWindow *other = GTK_WINDOW (gtk_window_new ());
  CcLevelBar *meter = g_object_new (CC_TYPE_LEVEL_BAR, NULL);
  g_object_ref_sink (meter);
  GvcMixerStream *first = stream (7), *replacement = stream (9);

  cc_level_bar_set_stream (meter, first, CC_STREAM_TYPE_OUTPUT);
  g_assert_cmpuint (captures, ==, 0); /* The original bug: unshown meter captures. */
  gtk_window_set_child (window, GTK_WIDGET (meter));
  gtk_window_present (window); drain ();
  focus (window);
  g_assert_cmpuint (captures, ==, 1);
  g_assert_cmpuint (device_index, ==, 7);
  latest->read (latest, sizeof (float), latest->read_data);
  g_assert_cmpfloat (gtk_level_bar_get_value (meter->level_bar), >, 0);

  guint before = opens;
  focus (window);
  g_assert_cmpuint (opens, ==, before); /* Duplicate activation does not churn. */
  focus (NULL);
  g_assert_cmpuint (captures, ==, 0);
  g_assert_cmpfloat (gtk_level_bar_get_value (meter->level_bar), ==, 0);
  cc_level_bar_set_stream (meter, replacement, CC_STREAM_TYPE_OUTPUT);
  g_object_unref (first);
  g_assert_cmpuint (captures, ==, 0);
  focus (window);
  g_assert_cmpuint (captures, ==, 1);
  g_assert_cmpuint (device_index, ==, 9);

  gtk_widget_set_visible (GTK_WIDGET (meter), FALSE); drain ();
  g_assert_cmpuint (captures, ==, 0);
  gtk_widget_set_visible (GTK_WIDGET (meter), TRUE); drain ();
  g_assert_cmpuint (captures, ==, 1);
  gtk_window_set_child (window, NULL); drain ();
  g_assert_cmpuint (captures, ==, 0);
  gtk_window_set_child (other, GTK_WIDGET (meter));
  gtk_window_present (other); drain (); focus (other);
  g_assert_cmpuint (captures, ==, 1);
  g_object_notify (G_OBJECT (window), "is-active");
  g_assert_cmpuint (captures, ==, 1); /* Old root no longer owns the meter. */

  cc_level_bar_set_stream (meter, NULL, CC_STREAM_TYPE_OUTPUT);
  g_assert_cmpuint (captures, ==, 0);
  focus (NULL); focus (other);
  g_assert_cmpuint (captures, ==, 0);
  cc_level_bar_set_stream (meter, replacement, CC_STREAM_TYPE_OUTPUT);
  g_assert_cmpuint (captures, ==, 1);
  focus (NULL);
  gtk_window_destroy (window); gtk_window_destroy (other);
  g_object_unref (meter); g_object_unref (replacement);
  g_assert_cmpuint (captures, ==, 0);
  g_assert_cmpuint (live_streams, ==, 0);
}
static void finalized (gpointer data, GObject *object) { *(gboolean *) data = TRUE; }
static void server_and_cleanup (void)
{
  GtkWindow *window = GTK_WINDOW (gtk_window_new ());
  CcLevelBar *meter = g_object_new (CC_TYPE_LEVEL_BAR, NULL);
  GvcMixerStream *old = stream (12), *fresh = stream (14);
  gboolean old_freed = FALSE, fresh_freed = FALSE;
  g_object_weak_ref (G_OBJECT (old), finalized, &old_freed);
  g_object_weak_ref (G_OBJECT (fresh), finalized, &fresh_freed);
  gtk_window_set_child (window, GTK_WIDGET (meter));
  gtk_window_present (window); drain (); focus (window);
  cc_level_bar_set_stream (meter, old, CC_STREAM_TYPE_OUTPUT);
  g_assert_cmpuint (captures, ==, 1);
  focus (NULL);
  g_object_set_data (old, "failed", GUINT_TO_POINTER (1));
  g_object_unref (old); /* GVC drops its reference during server replacement. */
  g_assert_false (old_freed);
  focus (window);
  g_assert_cmpuint (captures, ==, 0); /* No reconnect to a failed context. */
  cc_level_bar_set_stream (meter, fresh, CC_STREAM_TYPE_OUTPUT);
  g_assert_true (old_freed);
  g_assert_cmpuint (captures, ==, 1);
  g_assert_cmpuint (device_index, ==, 14);
  focus (NULL);
  connect_fails = TRUE;
  g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "*Failed to connect monitoring stream*");
  focus (window);
  g_test_assert_expected_messages ();
  g_assert_cmpuint (captures, ==, 0);
  g_assert_cmpuint (live_streams, ==, 0);
  connect_fails = FALSE;
  focus (NULL); focus (window);
  g_assert_cmpuint (captures, ==, 1);
  g_object_unref (fresh);
  g_assert_false (fresh_freed);
  focused = NULL;
  gtk_window_destroy (window); drain ();
  g_assert_true (fresh_freed);
  g_assert_cmpuint (captures, ==, 0);
  g_assert_cmpuint (live_streams, ==, 0);
}

int main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  gtk_init ();
  g_test_add_func ("/sound-meter/visibility-lifecycle", visibility_lifecycle);
  g_test_add_func ("/sound-meter/server-and-cleanup", server_and_cleanup);
  return g_test_run ();
}
