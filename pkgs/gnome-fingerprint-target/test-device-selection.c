#include <adwaita.h>
#include "gvc-mixer-control.h"

/* Keep the real GTK model and notifications; replace only GVC/Pulse I/O. */
struct _GvcMixerUIDevice { GObject parent; guint id; };
typedef struct { GObjectClass parent; } GvcMixerUIDeviceClass;
G_DEFINE_TYPE (GvcMixerUIDevice, gvc_mixer_ui_device, G_TYPE_OBJECT)
static void gvc_mixer_ui_device_class_init (GvcMixerUIDeviceClass *klass) {}
static void gvc_mixer_ui_device_init (GvcMixerUIDevice *self) {}
static GvcMixerUIDevice *devices[3];
static guint writes, last_choice;
static gboolean output_write;

GvcMixerUIDevice *gvc_mixer_control_lookup_output_id (GvcMixerControl *c, guint id)
{ return id < G_N_ELEMENTS (devices) ? devices[id] : NULL; }
GvcMixerUIDevice *gvc_mixer_control_lookup_input_id (GvcMixerControl *c, guint id)
{ return gvc_mixer_control_lookup_output_id (c, id); }
GvcMixerStream *gvc_mixer_control_lookup_stream_id (GvcMixerControl *c, guint id) { return NULL; }
guint gvc_mixer_ui_device_get_stream_id (GvcMixerUIDevice *d) { return d->id; }
const char *gvc_mixer_ui_device_get_icon_name (GvcMixerUIDevice *d) { return "audio-card"; }
const char *gvc_mixer_ui_device_get_origin (GvcMixerUIDevice *d) { return ""; }
const char *gvc_mixer_ui_device_get_description (GvcMixerUIDevice *d) { return "Test audio device"; }
const char *gvc_mixer_stream_get_name (GvcMixerStream *s) { return "test"; }
void gvc_mixer_control_change_output (GvcMixerControl *c, GvcMixerUIDevice *d)
{ writes++; last_choice = d->id; output_write = TRUE; }
void gvc_mixer_control_change_input (GvcMixerControl *c, GvcMixerUIDevice *d)
{ writes++; last_choice = d->id; output_write = FALSE; }

#include "cc-device-combo-row.c"

static void selection_lifecycle (gconstpointer data)
{
  gboolean is_output = GPOINTER_TO_INT (data);
  CcDeviceComboRow *row = g_object_ref_sink (g_object_new (CC_TYPE_DEVICE_COMBO_ROW, NULL));
  row->mixer_control = g_object_new (G_TYPE_OBJECT, NULL);
  row->is_output = is_output;
  writes = 0;
  for (guint i = 0; i < G_N_ELEMENTS (devices); i++) {
    devices[i] = g_object_new (gvc_mixer_ui_device_get_type (), NULL);
    devices[i]->id = i;
    device_added_cb (row, i);
  }
  g_assert_cmpuint (writes, ==, 0);
  device_update_cb (row, 1); /* Server chooses headset. */
  g_assert_cmpuint (writes, ==, 0);
  g_assert_true (cc_device_combo_row_get_device (row) == devices[1]);

  device_removed_cb (row, 1); /* Headset disappears: fallback is not a user choice. */
  g_assert_cmpuint (writes, ==, 0);
  device_added_cb (row, 1);
  device_update_cb (row, 1); /* Server restores remembered headset. */
  g_assert_cmpuint (writes, ==, 0);
  g_assert_true (cc_device_combo_row_get_device (row) == devices[1]);

  device_removed_cb (row, 0); /* Removing an earlier row changes index only. */
  g_assert_cmpuint (writes, ==, 0);
  g_assert_true (cc_device_combo_row_get_device (row) == devices[1]);

  adw_combo_row_set_selected (ADW_COMBO_ROW (row), 0); /* User chooses remaining phone device. */
  g_assert_cmpuint (writes, ==, 1);
  g_assert_cmpuint (last_choice, ==, 2);
  g_assert_cmpint (output_write, ==, is_output);
  device_removed_cb (row, 1);
  device_removed_cb (row, 2); /* Empty list and first returning device are also passive. */
  device_added_cb (row, 0);
  g_assert_cmpuint (writes, ==, 1);

  g_object_unref (row);
  for (guint i = 0; i < G_N_ELEMENTS (devices); i++) g_clear_object (&devices[i]);
}
int main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  adw_init ();
  cc_sound_register_resource ();
  g_type_ensure (gvc_mixer_ui_device_get_type ());
  g_test_add_data_func ("/sound-device/output-hotplug", GINT_TO_POINTER (TRUE), selection_lifecycle);
  g_test_add_data_func ("/sound-device/input-hotplug", GINT_TO_POINTER (FALSE), selection_lifecycle);
  return g_test_run ();
}
