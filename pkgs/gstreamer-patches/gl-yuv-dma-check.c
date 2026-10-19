/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic pixels only: validate GPU I420/NV12 planes, color and buffer lifetime. */
#include <gst/allocators/gstdmabuf.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>
#include <string.h>

#define POOL_BUFFERS 8
#define FRAMES 24

static gboolean
check_image (GstSample *sample, GstBuffer *reference, const GstVideoInfo *expected, gchar **hash)
{
  GstBuffer *buffer = gst_sample_get_buffer (sample);
  GstVideoInfo info;
  GstVideoMeta *meta = gst_buffer_get_video_meta (buffer);
  if (!gst_video_info_from_caps (&info, gst_sample_get_caps (sample)) || !meta
      || GST_VIDEO_INFO_FORMAT (&info) != GST_VIDEO_INFO_FORMAT (expected)
      || info.width != expected->width || info.height != expected->height
      || meta->n_planes != GST_VIDEO_INFO_N_PLANES (expected)
      || gst_buffer_n_memory (buffer) != meta->n_planes)
    return FALSE;
  for (guint p = 0; p < GST_VIDEO_INFO_N_PLANES (&info); ++p)
    {
      guint index, length;
      gsize skip;
      if (!gst_buffer_find_memory (buffer, meta->offset[p], 1, &index, &length, &skip) || index != p
          || skip != 0
          || meta->stride[p]
                 < GST_VIDEO_INFO_COMP_WIDTH (&info, p) * GST_VIDEO_INFO_COMP_PSTRIDE (&info, p))
        return FALSE;
      GstMemory *memory = gst_buffer_peek_memory (buffer, p);
      gsize extent
          = (gsize)meta->stride[p] * (GST_VIDEO_INFO_COMP_HEIGHT (&info, p) - 1)
            + GST_VIDEO_INFO_COMP_WIDTH (&info, p) * GST_VIDEO_INFO_COMP_PSTRIDE (&info, p);
      if (!gst_is_dmabuf_memory (memory) || extent > gst_memory_get_sizes (memory, NULL, NULL))
        return FALSE;
    }
  GstVideoFrame actual, want;
  if (!gst_video_frame_map (&actual, &info, buffer, GST_MAP_READ))
    return FALSE;
  if (!gst_video_frame_map (&want, expected, reference, GST_MAP_READ))
    {
      gst_video_frame_unmap (&actual);
      return FALSE;
    }
  gboolean ok = TRUE;
  guint max_error = 0;
  GChecksum *sum = g_checksum_new (G_CHECKSUM_SHA256);
  for (guint p = 0; p < GST_VIDEO_INFO_N_PLANES (&info); ++p)
    {
      guint width
          = GST_VIDEO_FRAME_COMP_WIDTH (&actual, p) * GST_VIDEO_FRAME_COMP_PSTRIDE (&actual, p);
      guint height = GST_VIDEO_FRAME_COMP_HEIGHT (&actual, p);
      for (guint y = 0; y < height; ++y)
        {
          const guint8 *a = GST_VIDEO_FRAME_PLANE_DATA (&actual, p)
                            + (gsize)y * GST_VIDEO_FRAME_PLANE_STRIDE (&actual, p);
          const guint8 *b = GST_VIDEO_FRAME_PLANE_DATA (&want, p)
                            + (gsize)y * GST_VIDEO_FRAME_PLANE_STRIDE (&want, p);
          g_checksum_update (sum, a, width);
          for (guint x = 0; x < width; ++x)
            {
              guint error = ABS ((gint)a[x] - b[x]);
              max_error = MAX (max_error, error);
              ok = ok && error <= 2;
            }
        }
    }
  if (!ok)
    g_printerr ("Synthetic color mismatch: maximum channel error %u\n", max_error);
  *hash = g_strdup (g_checksum_get_string (sum));
  g_checksum_free (sum);
  gst_video_frame_unmap (&want);
  gst_video_frame_unmap (&actual);
  return ok;
}

static gboolean
run_case (const gchar *render_node, gboolean cpu_cached, GstVideoFormat format, guint width,
          guint height)
{
  gchar *description = g_strdup_printf (
      "appsrc name=source format=time is-live=true ! glupload ! glcolorconvert ! "
      "video/x-raw(memory:GLMemory),format=%s,colorimetry=bt709 ! "
      "gldownload ! aperturelinear render-node=%s cpu-cached=%s ! "
      "appsink name=sink sync=false max-buffers=1 enable-last-sample=false",
      gst_video_format_to_string (format), render_node, cpu_cached ? "true" : "false");
  GError *error = NULL;
  GstElement *pipeline = gst_parse_launch (description, &error);
  g_free (description);
  if (error || !pipeline)
    {
      g_printerr ("Pipeline: %s\n", error ? error->message : "absent");
      g_clear_error (&error);
      gst_clear_object (&pipeline);
      return FALSE;
    }
  GstVideoInfo in_info, out_info;
  gst_video_info_set_format (&in_info, GST_VIDEO_FORMAT_RGBA, width, height);
  gst_video_colorimetry_from_string (&in_info.colorimetry, "sRGB");
  in_info.fps_n = 30;
  in_info.fps_d = 1;
  gst_video_info_set_format (&out_info, format, width, height);
  gst_video_colorimetry_from_string (&out_info.colorimetry, "bt709");
  out_info.fps_n = 30;
  out_info.fps_d = 1;
  GstVideoConverter *converter = gst_video_converter_new (&in_info, &out_info, NULL);
  GstCaps *caps = gst_video_info_to_caps (&in_info);
  GstElement *source = gst_bin_get_by_name (GST_BIN (pipeline), "source");
  GstElement *sink = gst_bin_get_by_name (GST_BIN (pipeline), "sink");
  gst_app_src_set_caps (GST_APP_SRC (source), caps);
  GstBufferPool *pool = gst_buffer_pool_new ();
  GstStructure *config = gst_buffer_pool_get_config (pool);
  gst_buffer_pool_config_set_params (config, caps, in_info.size, POOL_BUFFERS, POOL_BUFFERS);
  gst_caps_unref (caps);
  gboolean ok = converter && gst_buffer_pool_set_config (pool, config)
                && gst_buffer_pool_set_active (pool, TRUE);
  ok = ok && gst_element_set_state (pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  GstSample *held = NULL;
  GstBuffer *held_reference = NULL;
  gchar *original_hash = NULL;
  GstBufferPoolAcquireParams params = { .flags = GST_BUFFER_POOL_ACQUIRE_FLAG_DONTWAIT };
  guint frames = 0;
  for (guint frame = 0; ok && frame < FRAMES; ++frame)
    {
      GstBuffer *owner = NULL;
      if (gst_buffer_pool_acquire_buffer (pool, &owner, &params) != GST_FLOW_OK)
        {
          ok = FALSE;
          break;
        }
      GstBuffer *reference = gst_buffer_new_allocate (NULL, out_info.size, NULL);
      GstVideoFrame input, expected;
      gboolean input_mapped = gst_video_frame_map (&input, &in_info, owner, GST_MAP_WRITE);
      gboolean output_mapped = gst_video_frame_map (&expected, &out_info, reference, GST_MAP_WRITE);
      ok = input_mapped && output_mapped;
      if (ok)
        {
          for (guint y = 0; y < height; ++y)
            {
              guint8 *row = GST_VIDEO_FRAME_PLANE_DATA (&input, 0)
                            + (gsize)y * GST_VIDEO_FRAME_PLANE_STRIDE (&input, 0);
              for (guint x = 0; x < width; ++x)
                {
                  /* Smooth spatial ramps and a changing frame base expose stale planes,
                   * flips and stride errors. The CPU oracle also covers color range,
                   * matrix and U/V ordering without real camera pixels. */
                  row[x * 4] = 20 + (x * 120) / width + frame * 3;
                  row[x * 4 + 1] = 40 + (y * 120) / height + frame * 2;
                  row[x * 4 + 2] = 192 - ((x + y) * 64) / (width + height) - frame;
                  row[x * 4 + 3] = 255;
                }
            }
          gst_video_converter_frame (converter, &input, &expected);
        }
      if (output_mapped)
        gst_video_frame_unmap (&expected);
      if (input_mapped)
        gst_video_frame_unmap (&input);
      if (!ok)
        {
          gst_buffer_unref (owner);
          gst_buffer_unref (reference);
          break;
        }
      GstBuffer *buffer = gst_buffer_new ();
      gst_buffer_append_memory (buffer,
                                gst_memory_share (gst_buffer_peek_memory (owner, 0), 0, -1));
      gst_buffer_add_parent_buffer_meta (buffer, owner);
      gst_buffer_unref (owner);
      GST_BUFFER_PTS (buffer) = frame * GST_SECOND / 30;
      GST_BUFFER_DURATION (buffer) = GST_SECOND / 30;
      ok = gst_app_src_push_buffer (GST_APP_SRC (source), buffer) == GST_FLOW_OK;
      GstSample *sample = gst_app_sink_try_pull_sample (GST_APP_SINK (sink), 5 * GST_SECOND);
      gchar *hash = NULL;
      ok = ok && sample && check_image (sample, reference, &out_info, &hash);
      if (ok && frame == 0)
        {
          held = gst_sample_ref (sample);
          held_reference = gst_buffer_ref (reference);
          original_hash = g_strdup (hash);
        }
      if (ok)
        ++frames;
      g_free (hash);
      gst_clear_sample (&sample);
      gst_buffer_unref (reference);
    }
  gst_app_src_end_of_stream (GST_APP_SRC (source));
  GstBus *bus = gst_element_get_bus (pipeline);
  GstMessage *message = gst_bus_timed_pop_filtered (bus, ok ? 5 * GST_SECOND : 0,
                                                    GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  gboolean eos = message && GST_MESSAGE_TYPE (message) == GST_MESSAGE_EOS;
  if (message && GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR)
    {
      gst_message_parse_error (message, &error, NULL);
      g_printerr ("Stream: %s\n", error->message);
      g_clear_error (&error);
    }
  gst_clear_message (&message);
  gst_object_unref (bus);
  ok = gst_element_set_state (pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE && ok;
  gst_object_unref (source);
  gst_object_unref (sink);
  gst_object_unref (pipeline);
  GstBuffer *available[POOL_BUFFERS] = { NULL };
  guint count = 0;
  while (count < POOL_BUFFERS
         && gst_buffer_pool_acquire_buffer (pool, &available[count], &params) == GST_FLOW_OK)
    {
      gst_buffer_memset (available[count], 0, 0xa5, gst_buffer_get_size (available[count]));
      ++count;
    }
  gchar *final_hash = NULL;
  gboolean stable = held && check_image (held, held_reference, &out_info, &final_hash)
                    && !g_strcmp0 (original_hash, final_hash);
  g_print ("format=%s width=%u height=%u frames=%u available=%u held_stable=%d eos=%d valid=%d\n",
           gst_video_format_to_string (format), width, height, frames, count, stable, eos, ok);
  g_free (original_hash);
  g_free (final_hash);
  for (guint i = 0; i < count; ++i)
    gst_buffer_unref (available[i]);
  gst_clear_sample (&held);
  gst_clear_buffer (&held_reference);
  gst_buffer_pool_set_active (pool, FALSE);
  gst_object_unref (pool);
  if (converter)
    gst_video_converter_free (converter);
  return ok && eos && stable && count == POOL_BUFFERS && frames == FRAMES;
}

int
main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  if (argc != 2 && (argc != 3 || strcmp (argv[2], "cached")))
    return 2;
  gboolean cpu_cached = argc == 3;
  const GstVideoFormat formats[] = { GST_VIDEO_FORMAT_I420, GST_VIDEO_FORMAT_NV12 };
  for (guint f = 0; f < G_N_ELEMENTS (formats); ++f)
    if (!run_case (argv[1], cpu_cached, formats[f], 646, 482)
        || !run_case (argv[1], cpu_cached, formats[f], 1436, 1080))
      return 1;
  return 0;
}
