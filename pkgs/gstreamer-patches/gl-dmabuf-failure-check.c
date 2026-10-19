/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Exercise the real GL DMA pool with deliberately invalid producer buffers.
 * No camera, pixel capture or hardware codec is involved. */
#define _GNU_SOURCE
#include <sys/mman.h>
#include <unistd.h>

#include <gst/allocators/gstdmabuf.h>
#include <gst/gl/gl.h>
#include <gst/gl/egl/gstglmemoryegl.h>
#include <ext/gl/gstgldmabufbufferpool.h>

typedef enum
{
  ACQUIRE_FLUSHING,
  MISSING_META,
  MISSING_MEMORY,
  NOT_DMABUF,
  INVALID_IMPORT,
  RESTART_EMPTY
} Failure;

typedef struct
{
  GstBufferPool parent;
  Failure failure;
  guint allocated;
  guint destroyed;
} FaultPool;

typedef GstBufferPoolClass FaultPoolClass;
G_DEFINE_TYPE (FaultPool, fault_pool, GST_TYPE_BUFFER_POOL);

static void
buffer_destroyed (gpointer data, GstMiniObject * object)
{
  FaultPool *self = data;

  (void) object;
  self->destroyed++;
}

static GstFlowReturn
fault_pool_alloc (GstBufferPool * pool, GstBuffer ** buffer,
    GstBufferPoolAcquireParams * params)
{
  FaultPool *self = (FaultPool *) pool;
  GstBuffer *buf;
  GstVideoInfo info;

  (void) params;
  if (self->failure == ACQUIRE_FLUSHING)
    return GST_FLOW_FLUSHING;

  gst_video_info_set_format (&info, GST_VIDEO_FORMAT_RGBA, 64, 32);
  buf = gst_buffer_new ();
  if (self->failure == INVALID_IMPORT) {
    GstAllocator *allocator = gst_dmabuf_allocator_new ();
    int fd = memfd_create ("invalid-camera-dmabuf", MFD_CLOEXEC);

    g_assert_cmpint (fd, >=, 0);
    g_assert_cmpint (ftruncate (fd, info.size), ==, 0);
    gst_buffer_append_memory (buf,
        gst_dmabuf_allocator_alloc (allocator, fd, info.size));
    gst_object_unref (allocator);
  } else if (self->failure != MISSING_MEMORY) {
    gst_buffer_append_memory (buf, gst_allocator_alloc (NULL, info.size, NULL));
  }

  if (self->failure != MISSING_META)
    gst_buffer_add_video_meta_full (buf, GST_VIDEO_FRAME_FLAG_NONE,
        GST_VIDEO_INFO_FORMAT (&info), info.width, info.height,
        GST_VIDEO_INFO_N_PLANES (&info), info.offset, info.stride);

  gst_mini_object_weak_ref (GST_MINI_OBJECT (buf), buffer_destroyed, self);
  self->allocated++;
  *buffer = buf;
  return GST_FLOW_OK;
}

static void
fault_pool_class_init (FaultPoolClass * klass)
{
  klass->alloc_buffer = fault_pool_alloc;
}

static void
fault_pool_init (FaultPool * self)
{
  (void) self;
}

static void
caps_destroyed (gpointer data, GstMiniObject * object)
{
  guint *count = data;

  (void) object;
  (*count)++;
}

static void
check_failure (gconstpointer data)
{
  Failure failure = GPOINTER_TO_UINT (data);
  GstGLDisplay *display = gst_gl_display_new ();
  GstGLContext *context = gst_gl_context_new (display);
  GError *error = NULL;
  FaultPool *producer = g_object_new (fault_pool_get_type (), NULL);
  GstCaps *dma_caps = gst_caps_from_string (
      "video/x-raw(memory:DMABuf), format=DMA_DRM, drm-format=AB24, "
      "width=64, height=32, framerate=30/1");
  GstCaps *gl_caps = gst_caps_from_string (
      "video/x-raw(memory:GLMemory), format=RGBA, texture-target=2D, "
      "width=64, height=32, framerate=30/1");
  GstBufferPool *pool;
  GstStructure *config;
  GstAllocator *allocator;
  guint caps_freed = 0;

  g_assert_true (gst_gl_context_create (context, NULL, &error));
  g_assert_no_error (error);
  gst_gl_memory_egl_init_once ();
  producer->failure = failure;
  gst_mini_object_weak_ref (GST_MINI_OBJECT (dma_caps), caps_destroyed,
      &caps_freed);
  pool = gst_gl_dmabuf_buffer_pool_new (context, GST_BUFFER_POOL (producer),
      dma_caps);
  config = gst_buffer_pool_get_config (pool);
  gst_buffer_pool_config_set_params (config, gl_caps, 64 * 32 * 4, 0, 0);
  allocator = gst_allocator_find (GST_GL_MEMORY_EGL_ALLOCATOR_NAME);
  g_assert_nonnull (allocator);
  gst_buffer_pool_config_set_allocator (config, allocator, NULL);
  g_assert_true (gst_buffer_pool_set_config (pool, config));
  gst_object_unref (allocator);
  gst_caps_unref (gl_caps);
  gst_caps_unref (dma_caps);

  for (guint cycle = 0; cycle < 3; cycle++) {
    GstBuffer *buffer = NULL;
    GstFlowReturn result;

    g_assert_true (gst_buffer_pool_set_active (pool, TRUE));
    if (failure != RESTART_EMPTY) {
      result = gst_buffer_pool_acquire_buffer (pool, &buffer, NULL);
      g_assert_cmpint (result, ==,
          failure == ACQUIRE_FLUSHING ? GST_FLOW_FLUSHING : GST_FLOW_ERROR);
      g_assert_null (buffer);
    }
    g_assert_true (gst_buffer_pool_set_active (pool, FALSE));
    g_assert_cmpuint (producer->destroyed, ==, producer->allocated);
  }

  gst_object_unref (pool);
  gst_object_unref (producer);
  g_assert_cmpuint (caps_freed, ==, 1);
  gst_object_unref (context);
  gst_object_unref (display);
}

int
main (int argc, char **argv)
{
  const char *names[] = {
    "acquire-flushing", "missing-meta", "missing-memory", "not-dmabuf",
    "invalid-import", "restart-empty"
  };

  gst_init (&argc, &argv);
  g_test_init (&argc, &argv, NULL);
  for (guint i = 0; i < G_N_ELEMENTS (names); i++) {
    gchar *name = g_strdup_printf ("/gl-dmabuf/%s", names[i]);

    g_test_add_data_func (name, GUINT_TO_POINTER (i), check_failure);
    g_free (name);
  }
  return g_test_run ();
}
