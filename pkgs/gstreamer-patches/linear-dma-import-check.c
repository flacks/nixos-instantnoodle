/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Validate the adapter's backing allocations without cameras or rendering.
 * Visible rows do not necessarily describe the complete GPU allocation. */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <fcntl.h>
#include <gbm.h>
#include <gst/allocators/gstdmabuf.h>
#include <gst/base/gstbasetransform.h>
#include <gst/video/video.h>
#include <string.h>
#include <unistd.h>

static gboolean
check_layout (GstElement *adapter, struct gbm_device *device, EGLDisplay display,
              PFNEGLCREATEIMAGEKHRPROC create_image, PFNEGLDESTROYIMAGEKHRPROC destroy_image,
              GstVideoFormat format, guint width, guint height)
{
  GstVideoInfo info;
  gst_video_info_set_format (&info, format, width, height);
  GstCaps *caps = gst_caps_new_simple ("video/x-raw", "format", G_TYPE_STRING, "DMA_DRM",
                                       "drm-format", G_TYPE_STRING,
                                       format == GST_VIDEO_FORMAT_RGBA   ? "AB24"
                                       : format == GST_VIDEO_FORMAT_NV12 ? "NV12"
                                                                         : "YU12",
                                       "width", G_TYPE_INT, width, "height", G_TYPE_INT, height,
                                       "framerate", GST_TYPE_FRACTION, 30, 1, NULL);
  gst_caps_set_features (caps, 0, gst_caps_features_new (GST_CAPS_FEATURE_MEMORY_DMABUF, NULL));
  GstQuery *query = gst_query_new_allocation (caps, TRUE);
  gst_caps_unref (caps);
  GstBaseTransformClass *klass = GST_BASE_TRANSFORM_GET_CLASS (adapter);
  gboolean ok = klass->propose_allocation (GST_BASE_TRANSFORM (adapter), NULL, query);
  GstBufferPool *pool = NULL;
  GstBuffer *buffer = NULL;
  ok = ok && gst_query_get_n_allocation_pools (query) == 1;
  if (ok)
    gst_query_parse_nth_allocation_pool (query, 0, &pool, NULL, NULL, NULL);
  ok = ok && gst_buffer_pool_set_active (pool, TRUE);
  if (ok)
    ok = gst_buffer_pool_acquire_buffer (pool, &buffer, NULL) == GST_FLOW_OK;
  GstVideoMeta *meta = buffer ? gst_buffer_get_video_meta (buffer) : NULL;
  ok = ok && meta && meta->n_planes == GST_VIDEO_INFO_N_PLANES (&info)
       && gst_buffer_n_memory (buffer) == meta->n_planes;
  if (ok && format == GST_VIDEO_FORMAT_NV12)
    {
      GstCaps *input;
      gst_query_parse_allocation (query, &input, NULL);
      GstCaps *output = gst_caps_copy (input);
      GstStructure *s = gst_caps_get_structure (output, 0);
      gst_structure_remove_field (s, "drm-format");
      gst_structure_set (s, "format", G_TYPE_STRING, "NV12", NULL);
      gst_caps_set_features (output, 0,
                            gst_caps_features_new (GST_CAPS_FEATURE_MEMORY_SYSTEM_MEMORY, NULL));
      ok = klass->set_caps (GST_BASE_TRANSFORM (adapter), input, output)
           && klass->transform_ip (GST_BASE_TRANSFORM (adapter), buffer) == GST_FLOW_OK;
      gst_caps_unref (output);
      /* NV12 chroma rows contain both U and V. A stride wide enough for
       * only one component must be rejected before a CPU consumer maps it. */
      gint saved_stride = meta->stride[1];
      meta->stride[1] = GST_VIDEO_INFO_COMP_WIDTH (&info, 1);
      gboolean rejected
          = klass->transform_ip (GST_BASE_TRANSFORM (adapter), buffer) == GST_FLOW_ERROR;
      meta->stride[1] = saved_stride;
      g_print ("NV12 width=%u height=%u short_chroma_stride_rejected=%d\n", width, height,
               rejected);
      ok = ok && rejected;
    }
  if (ok)
    for (guint p = 0; p < meta->n_planes; ++p)
      {
        GstMemory *memory = gst_buffer_peek_memory (buffer, p);
        guint bytes_per_pixel = GST_VIDEO_INFO_COMP_PSTRIDE (&info, p);
        guint plane_width = GST_VIDEO_INFO_COMP_WIDTH (&info, p);
        guint plane_height = GST_VIDEO_INFO_COMP_HEIGHT (&info, p);
        guint32 drm_format = format == GST_VIDEO_FORMAT_RGBA             ? GBM_FORMAT_ABGR8888
                             : format == GST_VIDEO_FORMAT_NV12 && p == 1 ? GBM_FORMAT_GR88
                                                                         : GBM_FORMAT_R8;
        if (!gst_is_dmabuf_memory (memory) || meta->stride[p] <= 0)
          {
            ok = FALSE;
            break;
          }
        int fd = gst_dmabuf_memory_get_fd (memory);
        off_t backing_size = lseek (fd, 0, SEEK_END);
        gboolean seek_ok = lseek (fd, 0, SEEK_SET) == 0;
        struct gbm_bo *reference
            = gbm_bo_create (device, meta->stride[p] / bytes_per_pixel, plane_height, drm_format,
                             GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
        int reference_fd = reference ? gbm_bo_get_fd (reference) : -1;
        off_t reference_size = reference_fd >= 0 ? lseek (reference_fd, 0, SEEK_END) : -1;
        gboolean layout_ok = reference && gbm_bo_get_modifier (reference) == 0
                             && gbm_bo_get_plane_count (reference) == 1
                             && gbm_bo_get_stride (reference) == (guint)meta->stride[p];
        if (reference_fd >= 0)
          close (reference_fd);
        if (reference)
          gbm_bo_destroy (reference);
        EGLint attributes[] = {
          EGL_WIDTH,
          plane_width,
          EGL_HEIGHT,
          plane_height,
          EGL_LINUX_DRM_FOURCC_EXT,
          drm_format,
          EGL_DMA_BUF_PLANE0_FD_EXT,
          fd,
          EGL_DMA_BUF_PLANE0_OFFSET_EXT,
          0,
          EGL_DMA_BUF_PLANE0_PITCH_EXT,
          meta->stride[p],
          EGL_NONE,
        };
        EGLImageKHR image
            = create_image (display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attributes);
        EGLint error = eglGetError ();
        gboolean imported = image != EGL_NO_IMAGE_KHR;
        if (imported)
          destroy_image (display, image);
        gboolean plane_ok = seek_ok && layout_ok && reference_size > 0
                            && backing_size >= reference_size && imported;
        g_print ("format=%s width=%u height=%u plane=%u visible=%" G_GSIZE_FORMAT
                 " backing=%" G_GINT64_FORMAT " reference=%" G_GINT64_FORMAT
                 " imported=%d egl_error=0x%x ok=%d\n",
                 gst_video_format_to_string (format), width, height, p,
                 (gsize)meta->stride[p] * plane_height, (gint64)backing_size,
                 (gint64)reference_size, imported, error, plane_ok);
        ok = plane_ok && ok;
      }
  gst_clear_buffer (&buffer);
  if (pool)
    {
      ok = gst_buffer_pool_set_active (pool, FALSE) && ok;
      gst_object_unref (pool);
    }
  gst_query_unref (query);
  return ok;
}

int
main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  if (argc != 2 && (argc != 3 || strcmp (argv[2], "cached")))
    {
      g_printerr ("Usage: %s RENDER_NODE [cached]\n", argv[0]);
      return 2;
    }
  int fd = open (argv[1], O_RDWR | O_CLOEXEC);
  struct gbm_device *device = fd >= 0 ? gbm_create_device (fd) : NULL;
  PFNEGLGETPLATFORMDISPLAYEXTPROC get_display
      = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress ("eglGetPlatformDisplayEXT");
  PFNEGLCREATEIMAGEKHRPROC create_image
      = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress ("eglCreateImageKHR");
  PFNEGLDESTROYIMAGEKHRPROC destroy_image
      = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress ("eglDestroyImageKHR");
  EGLDisplay display
      = device && get_display ? get_display (EGL_PLATFORM_GBM_KHR, device, NULL) : EGL_NO_DISPLAY;
  gboolean initialized = display != EGL_NO_DISPLAY && eglInitialize (display, NULL, NULL);
  GstElement *adapter = gst_element_factory_make_full ("aperturelinear", "render-node", argv[1],
                                                       "cpu-cached", argc == 3, NULL);
  gboolean ok = initialized && create_image && destroy_image && adapter;
  if (ok)
    {
      /* Include heights whose GPU tail exceeds ordinary page-rounding slack,
       * plus the current preview/video and full-resolution sensor sizes. */
      const guint sizes[][2] = {
        { 160, 120 },   { 646, 482 },   { 1920, 1082 }, { 1436, 1078 },
        { 1436, 1080 }, { 2312, 1736 }, { 3992, 3000 },
      };
      const GstVideoFormat formats[]
          = { GST_VIDEO_FORMAT_RGBA, GST_VIDEO_FORMAT_I420, GST_VIDEO_FORMAT_NV12 };
      for (guint f = 0; f < G_N_ELEMENTS (formats); ++f)
        for (guint s = 0; s < G_N_ELEMENTS (sizes); ++s)
          ok = check_layout (adapter, device, display, create_image, destroy_image, formats[f],
                             sizes[s][0], sizes[s][1])
               && ok;
    }
  gst_clear_object (&adapter);
  if (initialized)
    eglTerminate (display);
  if (device)
    gbm_device_destroy (device);
  if (fd >= 0)
    close (fd);
  g_print ("allocation_import_ok=%d cached=%d\n", ok, argc == 3);
  return ok ? 0 : 1;
}
