/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Generated pixels only. A completed GPU output must not retain source pool
 * buffers. Recycle every source allocation while checking the held image. */
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>
#include <string.h>

#define INPUT_WIDTH 640
#define INPUT_HEIGHT 480
/* This height needs GPU tail padding beyond the visible rows and page slack. */
#define OUTPUT_WIDTH 646
#define OUTPUT_HEIGHT 482
#define POOL_BUFFERS 8
#define FRAMES 24

static gchar *
image_hash (GstBuffer *buffer)
{
  GstVideoMeta *meta = gst_buffer_get_video_meta (buffer);
  GstMapInfo map = GST_MAP_INFO_INIT;
  if (!meta || meta->n_planes != 1 || meta->format != GST_VIDEO_FORMAT_RGBA
      || meta->width != OUTPUT_WIDTH || meta->height != OUTPUT_HEIGHT
      || meta->stride[0] < OUTPUT_WIDTH * 4 || !gst_buffer_map (buffer, &map, GST_MAP_READ))
    return NULL;
  GChecksum *sum = g_checksum_new (G_CHECKSUM_SHA256);
  gboolean valid = meta->offset[0] + (gsize)(OUTPUT_HEIGHT - 1) * meta->stride[0]
                       + OUTPUT_WIDTH * 4 <= map.size;
  if (valid)
    for (guint y = 0; y < OUTPUT_HEIGHT; ++y)
      g_checksum_update (sum, map.data + meta->offset[0] + (gsize)y * meta->stride[0],
                         OUTPUT_WIDTH * 4);
  if (valid) {
    const guint8 expected[] = { 20, 40, 192, 255 };
    const guint8 *pixel = map.data + meta->offset[0];
    for (guint channel = 0; channel < 4; ++channel)
      valid = valid && ABS ((gint)pixel[channel] - expected[channel]) <= 1;
  }
  gchar *hash = valid ? g_strdup (g_checksum_get_string (sum)) : NULL;
  g_checksum_free (sum);
  gst_buffer_unmap (buffer, &map);
  return hash;
}

static guint
parent_count (GstBuffer *buffer)
{
  gpointer state = NULL;
  GstMeta *meta;
  guint count = 0;
  while ((meta = gst_buffer_iterate_meta (buffer, &state)))
    count += meta->info->api == GST_PARENT_BUFFER_META_API_TYPE;
  return count;
}

int
main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  if (argc != 2 && (argc != 3 || strcmp (argv[2], "cached"))) {
    g_printerr ("Usage: %s RENDER_NODE [cached]\n", argv[0]);
    return 2;
  }
  gchar *description = g_strdup_printf (
      "appsrc name=source format=time is-live=true ! glupload ! glcolorconvert ! "
      "glshader ! video/x-raw(memory:GLMemory),format=RGBA,width=%u,height=%u,"
      "pixel-aspect-ratio=1/1 ! gldownload ! aperturelinear render-node=%s cpu-cached=%s ! "
      "appsink name=sink sync=false max-buffers=1 enable-last-sample=false",
      OUTPUT_WIDTH, OUTPUT_HEIGHT, argv[1], argc == 3 ? "true" : "false");
  GError *error = NULL;
  GstElement *pipeline = gst_parse_launch (description, &error);
  g_free (description);
  if (error || !pipeline) {
    g_printerr ("pipeline: %s\n", error ? error->message : "absent");
    g_clear_error (&error);
    gst_clear_object (&pipeline);
    return 2;
  }
  GstElement *source = gst_bin_get_by_name (GST_BIN (pipeline), "source");
  GstElement *sink = gst_bin_get_by_name (GST_BIN (pipeline), "sink");
  GstCaps *caps = gst_caps_new_simple (
      "video/x-raw", "format", G_TYPE_STRING, "RGBA", "width", G_TYPE_INT, INPUT_WIDTH,
      "height", G_TYPE_INT, INPUT_HEIGHT, "framerate", GST_TYPE_FRACTION, 30, 1,
      "pixel-aspect-ratio", GST_TYPE_FRACTION, 1, 1, NULL);
  gst_app_src_set_caps (GST_APP_SRC (source), caps);
  GstBufferPool *pool = gst_buffer_pool_new ();
  GstStructure *config = gst_buffer_pool_get_config (pool);
  gst_buffer_pool_config_set_params (config, caps, INPUT_WIDTH * INPUT_HEIGHT * 4,
                                     POOL_BUFFERS, POOL_BUFFERS);
  gst_caps_unref (caps);
  gboolean ok = gst_buffer_pool_set_config (pool, config) && gst_buffer_pool_set_active (pool, TRUE);
  ok = ok && gst_element_set_state (pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  GstBuffer *held = NULL;
  gchar *original_hash = NULL;
  guint before = 0;
  GstBufferPoolAcquireParams params = { .flags = GST_BUFFER_POOL_ACQUIRE_FLAG_DONTWAIT };
  for (guint frame = 0; ok && frame < FRAMES; ++frame) {
    GstBuffer *owner = NULL;
    ok = gst_buffer_pool_acquire_buffer (pool, &owner, &params) == GST_FLOW_OK;
    if (!ok) {
      g_printerr ("input pool exhausted at frame %u\n", frame);
      break;
    }
    GstMapInfo map = GST_MAP_INFO_INIT;
    ok = gst_buffer_map (owner, &map, GST_MAP_WRITE);
    if (ok) {
      for (gsize i = 0; i < map.size; i += 4) {
        map.data[i] = 20 + frame * 7;
        map.data[i + 1] = 40 + frame * 5;
        map.data[i + 2] = 192 - frame * 3;
        map.data[i + 3] = 255;
      }
      gst_buffer_unmap (owner, &map);
    }
    /* Match pipewiresrc's shared-memory wrapper and parent ownership. */
    GstBuffer *input = gst_buffer_new ();
    gst_buffer_append_memory (input, gst_memory_share (gst_buffer_peek_memory (owner, 0), 0, -1));
    gst_buffer_add_parent_buffer_meta (input, owner);
    gst_buffer_unref (owner);
    GST_BUFFER_PTS (input) = frame * GST_SECOND / 30;
    GST_BUFFER_DURATION (input) = GST_SECOND / 30;
    if (!ok) {
      gst_buffer_unref (input);
      break;
    }
    ok = gst_app_src_push_buffer (GST_APP_SRC (source), input) == GST_FLOW_OK;
    GstSample *sample = gst_app_sink_try_pull_sample (GST_APP_SINK (sink), 5 * GST_SECOND);
    ok = ok && sample != NULL;
    if (!sample)
      break;
    GstBuffer *output = gst_buffer_ref (gst_sample_get_buffer (sample));
    gst_sample_unref (sample);
    if (frame == 0) {
      held = output;
      before = parent_count (held);
      original_hash = image_hash (held);
      ok = original_hash != NULL;
    } else {
      gst_buffer_unref (output);
    }
  }
  /* Tear down all pipeline owners; keep only the independently allocated first
   * output. It must not pin the input pool once GPU processing is complete. */
  gst_app_src_end_of_stream (GST_APP_SRC (source));
  ok = gst_element_set_state (pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE && ok;
  gst_object_unref (source);
  gst_object_unref (sink);
  gst_object_unref (pipeline);
  GstBuffer *available[POOL_BUFFERS] = { NULL };
  guint count = 0;
  while (count < POOL_BUFFERS
         && gst_buffer_pool_acquire_buffer (pool, &available[count], &params) == GST_FLOW_OK) {
    /* Reuse all returned source buffers. The retained output must not change. */
    gst_buffer_memset (available[count], 0, 0xa5, gst_buffer_get_size (available[count]));
    ++count;
  }
  gchar *final_hash = held ? image_hash (held) : NULL;
  gboolean stable = original_hash && final_hash && !strcmp (original_hash, final_hash);
  g_print ("parents_before=%u source_buffers_available=%u "
           "expected=%u output_stable=%d pipeline_ok=%d\n", before,
           count, POOL_BUFFERS, stable, ok);
  for (guint i = 0; i < count; ++i)
    gst_buffer_unref (available[i]);
  gst_clear_buffer (&held);
  gst_buffer_pool_set_active (pool, FALSE);
  gst_object_unref (pool);
  g_free (original_hash);
  g_free (final_hash);
  return ok && stable && count == POOL_BUFFERS ? 0 : 1;
}
