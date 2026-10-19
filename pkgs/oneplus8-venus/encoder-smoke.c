/* SPDX-License-Identifier: GPL-2.0-only */
/* Encode synthetic pixels, then decode every frame in software. */
#include <gst/app/gstappsink.h>
#include <stdio.h>
#include <string.h>

typedef struct {
  FILE *file;
  guint64 bytes;
  guint packets;
  gboolean failed;
} EncodedOutput;

static GstPadProbeReturn
save_encoded (GstPad *pad, GstPadProbeInfo *info, gpointer user_data)
{
  EncodedOutput *output = user_data;
  GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER (info);
  GstMapInfo map;

  (void) pad;
  if (output->failed)
    return GST_PAD_PROBE_OK;
  if (!gst_buffer_map (buffer, &map, GST_MAP_READ))
    {
      output->failed = TRUE;
      return GST_PAD_PROBE_OK;
    }
  if (output->bytes + map.size > 32 * 1024 * 1024
      || fwrite (map.data, 1, map.size, output->file) != map.size)
    output->failed = TRUE;
  else
    {
      g_print ("ENCODED packet=%u offset=%" G_GUINT64_FORMAT " bytes=%" G_GSIZE_FORMAT
               " pts=%" G_GUINT64_FORMAT " flags=%x\n",
               output->packets, output->bytes, map.size, GST_BUFFER_PTS (buffer),
               GST_BUFFER_FLAGS (buffer));
      output->packets++;
      output->bytes += map.size;
    }
  gst_buffer_unmap (buffer, &map);
  return GST_PAD_PROBE_OK;
}

static gboolean
report_bus (GstBus *bus)
{
  gboolean ok = TRUE;
  GstMessage *message;

  while ((message = gst_bus_pop_filtered (bus, GST_MESSAGE_ERROR | GST_MESSAGE_WARNING)))
    {
      GError *error = NULL;
      gchar *debug = NULL;

      if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR)
        {
          gst_message_parse_error (message, &error, &debug);
          ok = FALSE;
        }
      else
        gst_message_parse_warning (message, &error, &debug);
      g_printerr ("%s: %s: %s (%s)\n", GST_MESSAGE_TYPE_NAME (message),
                  GST_OBJECT_NAME (message->src), error->message, debug ? debug : "");
      g_clear_error (&error);
      g_free (debug);
      gst_message_unref (message);
    }
  return ok;
}

int
main (int argc, char **argv)
{
  gchar *device_path = NULL;
  gchar *bitstream_path = NULL;
  EncodedOutput output = { 0 };
  gboolean software = FALSE;
  gboolean high_profile = FALSE;
  gint width = 1280, height = 720, rate = 30, requested_frames = 30;
  GOptionEntry options[] = {
    { "hardware", 0, 0, G_OPTION_ARG_STRING, &device_path, "Use a verified V4L2 encoder", "DEVICE" },
    { "software", 0, 0, G_OPTION_ARG_NONE, &software, "Use only software codecs", NULL },
    { "width", 0, 0, G_OPTION_ARG_INT, &width, "Even frame width, at most 1920", "PIXELS" },
    { "height", 0, 0, G_OPTION_ARG_INT, &height, "Even frame height, at most 1920", "PIXELS" },
    { "rate", 0, 0, G_OPTION_ARG_INT, &rate, "Frame rate: 15, 24, 25 or 30", "FPS" },
    { "frames", 0, 0, G_OPTION_ARG_INT, &requested_frames, "Frame count, at most 20 seconds", "COUNT" },
    { "bitstream", 0, 0, G_OPTION_ARG_FILENAME, &bitstream_path, "Save generated Annex B stream to a NEW file (32 MiB limit)", "PATH" },
    { "high-profile", 0, 0, G_OPTION_ARG_NONE, &high_profile, "Request hardware High profile with CABAC", NULL },
    { NULL }
  };
  gboolean ok = TRUE;
  guint frames = 0;
  GstClockTime last_pts = GST_CLOCK_TIME_NONE;
  GError *error = NULL;
  GOptionContext *context = g_option_context_new ("- bounded synthetic H.264 validation");

  setvbuf (stdout, NULL, _IONBF, 0);
  g_option_context_add_main_entries (context, options, NULL);
  gboolean parsed = g_option_context_parse (context, &argc, &argv, &error);
  g_option_context_free (context);
  gboolean hardware = device_path != NULL;

  if (!parsed || argc != 1 || hardware == software || (high_profile && !hardware)
      || width < 64 || height < 64 || width > 1920 || height > 1920
      || width % 2 || height % 2 || width * height > 1920 * 1080
      || ((width + 15) / 16) * ((height + 15) / 16) > 8192
      || (rate != 15 && rate != 24 && rate != 25 && rate != 30)
      || requested_frames < 1 || requested_frames > rate * 20
      || (hardware && (!g_str_has_prefix (device_path, "/dev/video")
                       || !device_path[10]
                       || strspn (device_path + 10, "0123456789") != strlen (device_path + 10))))
    {
      g_printerr ("Invalid encoder test request: %s; see --help\n",
                  error ? error->message : "mode, device, dimensions, rate or duration");
      g_clear_error (&error);
      g_free (device_path);
      g_free (bitstream_path);
      return 2;
    }
  guint macroblocks = ((width + 15) / 16) * ((height + 15) / 16);
  const gchar *requested_level = macroblocks <= 3600 && macroblocks * rate <= 108000 ? "3.1" : "4";
  const gchar *requested_profile = hardware ? (high_profile ? "high" : "baseline")
                                           : "constrained-baseline";
  if (bitstream_path)
    {
      output.file = fopen (bitstream_path, "wbx");
      if (!output.file)
        {
          perror ("Cannot create synthetic bitstream");
          g_free (bitstream_path);
          g_free (device_path);
          return 1;
        }
    }
  g_free (bitstream_path);

  /* Even registry scanning must avoid V4L2 in the host control test. */
  g_setenv ("GST_PLUGIN_LOADING_WHITELIST",
            hardware ? "coreelements,app,videotestsrc,video4linux2,openh264,videoparsersbad"
                     : "coreelements,app,videotestsrc,openh264,videoparsersbad", TRUE);
  gst_init (NULL, NULL);
  gchar *description = g_strdup_printf (
      "videotestsrc num-buffers=%d is-live=true pattern=ball ! "
      "video/x-raw,format=%s,width=%d,height=%d,framerate=%d/1,colorimetry=bt709 ! "
      "%s name=encoder ! video/x-h264,profile=%s,level=(string)%s ! "
      "h264parse name=parser ! video/x-h264,stream-format=byte-stream,alignment=au ! openh264dec ! "
      "appsink name=sink sync=false max-buffers=4 enable-last-sample=false",
      requested_frames, hardware ? "NV12" : "I420", width, height, rate,
      hardware ? "v4l2h264enc" : "openh264enc bitrate=6000000",
      requested_profile, requested_level);
  GstElement *pipeline = gst_parse_launch (description, &error);
  g_free (description);
  if (!pipeline || error)
    {
      g_printerr ("Pipeline construction failed: %s\n", error ? error->message : "no pipeline");
      g_clear_error (&error);
      gst_clear_object (&pipeline);
      g_free (device_path);
      if (output.file)
        fclose (output.file);
      return 1;
    }

  GstElement *encoder = gst_bin_get_by_name (GST_BIN (pipeline), "encoder");
  GstElement *parser = gst_bin_get_by_name (GST_BIN (pipeline), "parser");
  GstAppSink *sink = GST_APP_SINK (gst_bin_get_by_name (GST_BIN (pipeline), "sink"));
  GstBus *bus = gst_element_get_bus (pipeline);
  GstPad *pad = gst_element_get_static_pad (parser, "src");
  if (output.file)
    gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, save_encoded, &output, NULL);
  if (hardware)
    {
      /* V4L2 registers a factory for each probed device. Its device property
       * is read-only, so verify the selected factory before starting DMA. */
      gchar *device = NULL;

      g_object_get (encoder, "device", &device, NULL);
      ok = g_strcmp0 (device, device_path) == 0;
      g_print ("DEVICE requested=%s selected=%s verified=%d\n",
               device_path, device ? device : "absent", ok);
      g_free (device);
      if (high_profile)
        {
          GstStructure *controls = gst_structure_new ("controls", "h264_entropy_mode",
                                                      G_TYPE_INT, 1, NULL);

          g_object_set (encoder, "extra-controls", controls, NULL);
          gst_structure_free (controls);
        }
    }
  g_free (device_path);
  g_print ("START mode=%s encoder=%s source=synthetic-ball size=%dx%d fps=%d level=%s profile=%s frames=%d\n",
           hardware ? "hardware" : "software", hardware ? "v4l2h264enc" : "openh264enc",
           width, height, rate, requested_level, requested_profile, requested_frames);
  gint64 deadline = g_get_monotonic_time ()
                    + (10 + (requested_frames + rate - 1) / rate) * G_TIME_SPAN_SECOND;
  ok = ok && gst_element_set_state (pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  while (ok && g_get_monotonic_time () < deadline)
    {
      GstSample *sample = gst_app_sink_try_pull_sample (sink, GST_SECOND);

      ok = report_bus (bus);
      if (!sample)
        {
          if (gst_app_sink_is_eos (sink))
            break;
          continue;
        }
      const GstStructure *caps = gst_caps_get_structure (gst_sample_get_caps (sample), 0);
      GstBuffer *buffer = gst_sample_get_buffer (sample);
      gint decoded_width = 0, decoded_height = 0;

      ok = ok && gst_structure_get_int (caps, "width", &decoded_width)
           && gst_structure_get_int (caps, "height", &decoded_height)
           && decoded_width == width && decoded_height == height
           && GST_BUFFER_PTS_IS_VALID (buffer)
           && (!GST_CLOCK_TIME_IS_VALID (last_pts) || GST_BUFFER_PTS (buffer) > last_pts)
           && !GST_BUFFER_FLAG_IS_SET (buffer, GST_BUFFER_FLAG_CORRUPTED);
      last_pts = GST_BUFFER_PTS (buffer);
      frames++;
      gst_sample_unref (sample);
    }
  ok = report_bus (bus) && ok;
  gboolean eos = gst_app_sink_is_eos (sink);
  GstCaps *caps = gst_pad_get_current_caps (pad);
  gchar *caps_text = caps ? gst_caps_to_string (caps) : g_strdup ("absent");
  const gchar *level = caps ? gst_structure_get_string (gst_caps_get_structure (caps, 0), "level") : NULL;
  const gchar *profile = caps ? gst_structure_get_string (gst_caps_get_structure (caps, 0), "profile") : NULL;

  ok = ok && eos && frames == (guint) requested_frames
       && level && !strcmp (level, requested_level)
       && profile && !strcmp (profile, requested_profile);
  g_print ("RESULT ok=%d decoded_frames=%u eos=%d caps=%s\n", ok, frames, eos, caps_text);
  g_free (caps_text);
  gst_clear_caps (&caps);
  /* The caller also enforces a process deadline around driver teardown. */
  ok = gst_element_set_state (pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE && ok;
  if (output.file)
    {
      gboolean closed = fclose (output.file) == 0;

      ok = closed && !output.failed && ok;
      g_print ("BITSTREAM packets=%u bytes=%" G_GUINT64_FORMAT " saved=%d\n",
               output.packets, output.bytes, closed && !output.failed);
    }
  gst_object_unref (pad);
  gst_object_unref (encoder);
  gst_object_unref (parser);
  gst_object_unref (sink);
  gst_object_unref (bus);
  gst_object_unref (pipeline);
  g_print ("CLEANUP completed result=%s\n", ok ? "pass" : "fail");
  return ok ? 0 : 1;
}
