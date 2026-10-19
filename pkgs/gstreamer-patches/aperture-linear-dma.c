/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Experimental linear DMA allocation adapter. Only explicitly described
 * CPU-mappable RGBA, three-plane I420 and two-plane NV12 are accepted. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <gbm.h>
#include <gst/allocators/gstdmabuf.h>
#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <gst/video/video-info-dma.h>
#include <gst/video/video.h>
#include <msm_drm.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>

/* Linux UAPI value, missing from older libdrm copies of msm_drm.h. Allocation
 * still fails if the running kernel or GPU does not support this cache mode. */
#ifndef MSM_BO_CACHED_COHERENT
#define MSM_BO_CACHED_COHERENT 0x080000
#endif

/* Allocate linear render targets before GL work, instead of exporting tiled
 * textures afterward. GStreamer's GL DMA pool wraps and retains these buffers. */
typedef struct
{
  GstBufferPool parent;
  int fd;
  struct gbm_device *device;
  GstAllocator *allocator;
  GstVideoInfo info;
  guint plane_width[GST_VIDEO_MAX_PLANES];
  guint allocation_width[GST_VIDEO_MAX_PLANES];
  guint plane_height[GST_VIDEO_MAX_PLANES];
  gsize plane_size[GST_VIDEO_MAX_PLANES];
  gsize allocation_size[GST_VIDEO_MAX_PLANES];
  guint32 plane_format[GST_VIDEO_MAX_PLANES];
  gboolean cpu_cached;
} LinearDmaPool;

typedef struct
{
  GstBufferPoolClass parent_class;
} LinearDmaPoolClass;

/* This opt-in experiment requires MSM's coherent cached mapping support.
 * Never silently substitute a different mapping in a performance comparison. */
static int
linear_cached_fd (LinearDmaPool *self, gsize size)
{
  struct drm_msm_gem_new request = { .size = size, .flags = MSM_BO_CACHED_COHERENT };
  if (drmIoctl (self->fd, DRM_IOCTL_MSM_GEM_NEW, &request))
    return -1;
  int fd = -1;
  int exported = drmPrimeHandleToFD (self->fd, request.handle, DRM_CLOEXEC | DRM_RDWR, &fd);
  struct drm_gem_close close_request = { .handle = request.handle };
  drmIoctl (self->fd, DRM_IOCTL_GEM_CLOSE, &close_request);
  return exported ? -1 : fd;
}

G_DEFINE_TYPE (LinearDmaPool, linear_dma_pool, GST_TYPE_BUFFER_POOL)

static const gchar **
linear_pool_options (GstBufferPool *pool)
{
  (void)pool;
  static const gchar *options[] = {
    GST_BUFFER_POOL_OPTION_VIDEO_META,
    NULL,
  };
  return options;
}

static struct gbm_bo *
linear_plane_create (LinearDmaPool *self, guint plane)
{
  return gbm_bo_create (self->device, (self->allocation_width[plane] + 63) & ~63,
                        self->plane_height[plane], self->plane_format[plane],
                        GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
}

static gboolean
linear_pool_configure (GstBufferPool *pool, GstStructure *config)
{
  LinearDmaPool *self = (LinearDmaPool *)pool;
  GstCaps *caps;
  GstVideoInfoDmaDrm dma;
  guint min, max;
  if (!gst_buffer_pool_config_get_params (config, &caps, NULL, &min, &max) || !caps
      || !gst_video_info_dma_drm_from_caps (&dma, caps) || dma.drm_modifier != 0
      || !gst_video_info_dma_drm_to_video_info (&dma, &self->info) || !self->device)
    return FALSE;
  GstVideoFormat format = GST_VIDEO_INFO_FORMAT (&self->info);
  if (format != GST_VIDEO_FORMAT_RGBA && format != GST_VIDEO_FORMAT_I420
      && format != GST_VIDEO_FORMAT_NV12)
    return FALSE;
  if (self->info.width <= 0 || self->info.height <= 0 || self->info.width > G_MAXINT - 63)
    return FALSE;
  GstVideoAlignment alignment;
  gst_video_alignment_reset (&alignment);
  gst_buffer_pool_config_get_video_alignment (config, &alignment);
  /* The EGL images start at each plane's first pixel. Do not claim support
   * for an extra top/left offset or bottom padding that is not allocated. */
  if (alignment.padding_top || alignment.padding_left || alignment.padding_bottom)
    return FALSE;
  for (guint p = 0; p < GST_VIDEO_INFO_N_PLANES (&self->info); ++p)
    {
      guint bytes_per_pixel = GST_VIDEO_INFO_COMP_PSTRIDE (&self->info, p);
      alignment.stride_align[p] |= bytes_per_pixel * 64 - 1;
      /* NV12 stores U and V together. The low byte of GR88 is the first
       * component, matching the shader's R=U, G=V two-channel texture. */
      self->plane_format[p] = format == GST_VIDEO_FORMAT_RGBA ? GBM_FORMAT_ABGR8888
                              : bytes_per_pixel == 2          ? GBM_FORMAT_GR88
                                                              : GBM_FORMAT_R8;
    }
  GstVideoInfo aligned = self->info;
  if (!gst_video_info_align (&aligned, &alignment))
    return FALSE;
  gst_buffer_pool_config_set_video_alignment (config, &alignment);
  gsize size = 0;
  for (guint p = 0; p < GST_VIDEO_INFO_N_PLANES (&self->info); ++p)
    {
      guint bytes_per_pixel = GST_VIDEO_INFO_COMP_PSTRIDE (&self->info, p);
      self->plane_width[p] = GST_VIDEO_INFO_COMP_WIDTH (&self->info, p);
      self->plane_height[p] = GST_VIDEO_INFO_COMP_HEIGHT (&self->info, p);
      if (aligned.stride[p] <= 0 || (guint)aligned.stride[p] / bytes_per_pixel > G_MAXINT - 63)
        return FALSE;
      self->allocation_width[p] = aligned.stride[p] / bytes_per_pixel;
      struct gbm_bo *bo = linear_plane_create (self, p);
      if (!bo)
        return FALSE;
      guint stride = gbm_bo_get_stride (bo);
      guint64 extent = (guint64)stride * self->plane_height[p];
      gboolean valid = gbm_bo_get_modifier (bo) == 0 && gbm_bo_get_plane_count (bo) == 1
                       && stride >= (guint64)self->plane_width[p] * bytes_per_pixel
                       && stride == (guint)aligned.stride[p] && stride <= G_MAXINT
                       && extent <= G_MAXUINT - size;
      /* The GPU may access padding after the visible rows. Preserve GBM's
       * complete backing-object size when replacing its allocation with a
       * cached object; stride * height and page rounding are insufficient.
       * DMA-buf supports size discovery via SEEK_END, not arbitrary seeks. */
      gsize allocation_size = 0;
      if (valid && self->cpu_cached)
        {
          int fd = gbm_bo_get_fd (bo);
          off_t bytes = fd >= 0 ? lseek (fd, 0, SEEK_END) : -1;
          if (fd >= 0)
            close (fd);
          valid = bytes > 0 && (guint64)bytes >= extent && (guint64)bytes <= G_MAXSIZE;
          if (valid)
            allocation_size = (gsize)bytes;
        }
      gbm_bo_destroy (bo);
      if (!valid)
        return FALSE;
      self->info.stride[p] = (gint)stride;
      self->info.offset[p] = size;
      self->plane_size[p] = (gsize)extent;
      self->allocation_size[p] = allocation_size;
      size += extent;
    }
  self->info.size = size;
  /* Pool reset must preserve every padded plane, including the last row. */
  gst_buffer_pool_config_set_params (config, caps, (guint)size, min, max);
  return GST_BUFFER_POOL_CLASS (linear_dma_pool_parent_class)->set_config (pool, config);
}

static GstFlowReturn
linear_pool_allocate (GstBufferPool *pool, GstBuffer **out, GstBufferPoolAcquireParams *params)
{
  (void)params;
  LinearDmaPool *self = (LinearDmaPool *)pool;
  if (!self->device)
    return GST_FLOW_ERROR;
  GstBuffer *buffer = gst_buffer_new ();
  for (guint p = 0; p < GST_VIDEO_INFO_N_PLANES (&self->info); ++p)
    {
      int fd;
      if (self->cpu_cached)
        fd = linear_cached_fd (self, self->allocation_size[p]);
      else
        {
          struct gbm_bo *bo = linear_plane_create (self, p);
          if (!bo)
            goto failed;
          gboolean layout_ok = gbm_bo_get_modifier (bo) == 0 && gbm_bo_get_plane_count (bo) == 1
                               && gbm_bo_get_stride (bo) == (guint)self->info.stride[p];
          fd = layout_ok ? gbm_bo_get_fd (bo) : -1;
          gbm_bo_destroy (bo);
        }
      if (fd < 0)
        goto failed;
      GstMemory *memory = gst_dmabuf_allocator_alloc (self->allocator, fd, self->plane_size[p]);
      if (!memory)
        {
          close (fd);
          goto failed;
        }
      gst_buffer_append_memory (buffer, memory);
    }
  GstVideoMeta *meta = gst_buffer_add_video_meta_full (
      buffer, GST_VIDEO_FRAME_FLAG_NONE, GST_VIDEO_INFO_FORMAT (&self->info), self->info.width,
      self->info.height, GST_VIDEO_INFO_N_PLANES (&self->info), self->info.offset,
      self->info.stride);
  GST_META_FLAG_SET (meta, GST_META_FLAG_POOLED);
  GST_META_FLAG_SET (meta, GST_META_FLAG_LOCKED);
  *out = buffer;
  return GST_FLOW_OK;
failed:
  gst_buffer_unref (buffer);
  return GST_FLOW_ERROR;
}

static void
linear_pool_finalize (GObject *object)
{
  LinearDmaPool *self = (LinearDmaPool *)object;
  gst_clear_object (&self->allocator);
  if (self->device)
    gbm_device_destroy (self->device);
  if (self->fd >= 0)
    close (self->fd);
  G_OBJECT_CLASS (linear_dma_pool_parent_class)->finalize (object);
}

static void
linear_dma_pool_class_init (LinearDmaPoolClass *klass)
{
  GstBufferPoolClass *pool_class = GST_BUFFER_POOL_CLASS (klass);
  G_OBJECT_CLASS (klass)->finalize = linear_pool_finalize;
  pool_class->get_options = linear_pool_options;
  pool_class->set_config = linear_pool_configure;
  pool_class->alloc_buffer = linear_pool_allocate;
}

static void
linear_dma_pool_init (LinearDmaPool *self)
{
  self->fd = -1;
  self->allocator = gst_dmabuf_allocator_new ();
}

/* No pixel conversion occurs here. GstVideoMeta describes the actual strides
 * and byte offsets across the independently allocated DMA planes. */
typedef struct
{
  GstBaseTransform parent;
  gchar *render_node;
  GstVideoInfo info;
  gboolean cpu_cached;
} LinearDmaAdapter;

typedef struct
{
  GstBaseTransformClass parent_class;
} LinearDmaAdapterClass;

G_DEFINE_TYPE (LinearDmaAdapter, linear_dma_adapter, GST_TYPE_BASE_TRANSFORM)

static GstStaticPadTemplate dma_sink_template = GST_STATIC_PAD_TEMPLATE (
    "sink", GST_PAD_SINK, GST_PAD_ALWAYS,
    GST_STATIC_CAPS (
        "video/x-raw(memory:DMABuf),format=DMA_DRM,drm-format=(string){AB24,YU12,NV12}"));
static GstStaticPadTemplate dma_src_template
    = GST_STATIC_PAD_TEMPLATE ("src", GST_PAD_SRC, GST_PAD_ALWAYS,
                               GST_STATIC_CAPS ("video/x-raw,format=(string){RGBA,I420,NV12}"));

static GstCaps *
linear_dma_transform_caps (GstBaseTransform *self, GstPadDirection direction, GstCaps *caps,
                           GstCaps *filter)
{
  (void)self;
  GstCaps *result = gst_caps_new_empty ();
  const gchar *formats[] = { "RGBA", "I420", "NV12" };
  const gchar *drm_formats[] = { "AB24", "YU12", "NV12" };
  if (gst_caps_is_any (caps))
    {
      gst_caps_unref (result);
      result = gst_static_pad_template_get_caps (direction == GST_PAD_SINK ? &dma_src_template
                                                                           : &dma_sink_template);
    }
  else
    for (guint i = 0; i < gst_caps_get_size (caps); ++i)
      {
        for (guint f = 0; f < G_N_ELEMENTS (formats); ++f)
          {
            GstCaps *candidate = gst_caps_copy_nth (caps, i);
            GstStructure *s = gst_caps_get_structure (candidate, 0);
            if (direction == GST_PAD_SINK)
              gst_structure_set (s, "format", G_TYPE_STRING, "DMA_DRM", "drm-format", G_TYPE_STRING,
                                 drm_formats[f], NULL);
            else
              gst_structure_set (s, "format", G_TYPE_STRING, formats[f], NULL);
            if (!gst_caps_can_intersect (caps, candidate))
              {
                gst_caps_unref (candidate);
                continue;
              }
            if (direction == GST_PAD_SINK)
              {
                gst_structure_set (s, "format", G_TYPE_STRING, formats[f], NULL);
                gst_structure_remove_field (s, "drm-format");
                gst_caps_set_features (
                    candidate, 0,
                    gst_caps_features_new (GST_CAPS_FEATURE_MEMORY_SYSTEM_MEMORY, NULL));
              }
            else
              {
                gst_structure_set (s, "format", G_TYPE_STRING, "DMA_DRM", "drm-format",
                                   G_TYPE_STRING, drm_formats[f], NULL);
                gst_caps_set_features (
                    candidate, 0, gst_caps_features_new (GST_CAPS_FEATURE_MEMORY_DMABUF, NULL));
              }
            gst_caps_append (result, candidate);
          }
      }
  if (filter)
    {
      GstCaps *intersection = gst_caps_intersect_full (filter, result, GST_CAPS_INTERSECT_FIRST);
      gst_caps_unref (result);
      result = intersection;
    }
  return result;
}

static gboolean
linear_dma_set_caps (GstBaseTransform *self, GstCaps *input, GstCaps *output)
{
  LinearDmaAdapter *adapter = (LinearDmaAdapter *)self;
  GstVideoInfoDmaDrm dma;
  GstVideoInfo in_info, out_info;
  if (!gst_video_info_dma_drm_from_caps (&dma, input) || dma.drm_modifier != 0
      || !gst_video_info_dma_drm_to_video_info (&dma, &in_info)
      || !gst_video_info_from_caps (&out_info, output)
      || (in_info.finfo->format != GST_VIDEO_FORMAT_RGBA
          && in_info.finfo->format != GST_VIDEO_FORMAT_I420
          && in_info.finfo->format != GST_VIDEO_FORMAT_NV12)
      || !gst_video_info_is_equal (&in_info, &out_info))
    return FALSE;
  adapter->info = out_info;
  return TRUE;
}

static GstFlowReturn
linear_dma_transform_ip (GstBaseTransform *self, GstBuffer *buffer)
{
  LinearDmaAdapter *adapter = (LinearDmaAdapter *)self;
  const GstVideoInfo *info = &adapter->info;
  GstVideoMeta *meta = gst_buffer_get_video_meta (buffer);
  if (!meta || meta->format != GST_VIDEO_INFO_FORMAT (info)
      || meta->n_planes != GST_VIDEO_INFO_N_PLANES (info) || meta->width != (guint)info->width
      || meta->height != (guint)info->height || gst_buffer_n_memory (buffer) != meta->n_planes)
    return GST_FLOW_ERROR;
  for (guint p = 0; p < meta->n_planes; ++p)
    {
      guint bytes_per_pixel = GST_VIDEO_INFO_COMP_PSTRIDE (info, p);
      guint index, length;
      gsize skip;
      guint64 width = GST_VIDEO_INFO_COMP_WIDTH (info, p) * bytes_per_pixel;
      guint64 height = GST_VIDEO_INFO_COMP_HEIGHT (info, p);
      if (!width || !height || meta->stride[p] <= 0 || (guint64)meta->stride[p] < width
          || !gst_buffer_find_memory (buffer, meta->offset[p], 1, &index, &length, &skip)
          || index != p || skip != 0)
        return GST_FLOW_ERROR;
      GstMemory *memory = gst_buffer_peek_memory (buffer, p);
      if (!gst_is_dmabuf_memory (memory)
          || (guint64)meta->stride[p] * (height - 1) + width
                 > gst_memory_get_sizes (memory, NULL, NULL))
        return GST_FLOW_ERROR;
    }
  return GST_FLOW_OK;
}

static gboolean
linear_dma_propose_allocation (GstBaseTransform *self, GstQuery *decide, GstQuery *query)
{
  LinearDmaAdapter *adapter = (LinearDmaAdapter *)self;
  (void)decide;
  GstCaps *caps;
  GstVideoInfoDmaDrm info;
  gst_query_parse_allocation (query, &caps, NULL);
  if (!caps || !gst_video_info_dma_drm_from_caps (&info, caps))
    return FALSE;
  if (!adapter->render_node)
    return FALSE;
  GstBufferPool *pool = g_object_new (linear_dma_pool_get_type (), NULL);
  LinearDmaPool *linear = (LinearDmaPool *)pool;
  linear->fd = open (adapter->render_node, O_RDWR | O_CLOEXEC);
  linear->cpu_cached = adapter->cpu_cached;
  if (linear->fd >= 0 && linear->cpu_cached)
    {
      drmVersionPtr version = drmGetVersion (linear->fd);
      gboolean supported = version && version->name && !strcmp (version->name, "msm");
      if (version)
        drmFreeVersion (version);
      if (!supported)
        {
          gst_object_unref (pool);
          return FALSE;
        }
    }
  if (linear->fd >= 0)
    linear->device = gbm_create_device (linear->fd);
  GstStructure *config = gst_buffer_pool_get_config (pool);
  guint size = 0;
  gst_buffer_pool_config_set_params (config, caps, size, 2, 0);
  gst_buffer_pool_config_add_option (config, GST_BUFFER_POOL_OPTION_VIDEO_META);
  gboolean ok = gst_buffer_pool_set_config (pool, config);
  if (ok)
    {
      GstStructure *configured = gst_buffer_pool_get_config (pool);
      gst_buffer_pool_config_get_params (configured, NULL, &size, NULL, NULL);
      gst_structure_free (configured);
      gst_query_add_allocation_pool (query, pool, size, 2, 0);
      gst_query_add_allocation_meta (query, GST_VIDEO_META_API_TYPE, NULL);
    }
  gst_object_unref (pool);
  return ok;
}

enum
{
  PROP_0,
  PROP_RENDER_NODE,
  PROP_CPU_CACHED
};

static void
adapter_set_property (GObject *object, guint id, const GValue *value, GParamSpec *pspec)
{
  LinearDmaAdapter *self = (LinearDmaAdapter *)object;
  if (id == PROP_RENDER_NODE)
    {
      g_free (self->render_node);
      self->render_node = g_value_dup_string (value);
    }
  else if (id == PROP_CPU_CACHED)
    self->cpu_cached = g_value_get_boolean (value);
  else
    {
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
    }
}

static void
adapter_get_property (GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
  if (id == PROP_RENDER_NODE)
    g_value_set_string (value, ((LinearDmaAdapter *)object)->render_node);
  else if (id == PROP_CPU_CACHED)
    g_value_set_boolean (value, ((LinearDmaAdapter *)object)->cpu_cached);
  else
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
}

static void
adapter_finalize (GObject *object)
{
  g_free (((LinearDmaAdapter *)object)->render_node);
  G_OBJECT_CLASS (linear_dma_adapter_parent_class)->finalize (object);
}

static void
linear_dma_adapter_class_init (LinearDmaAdapterClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  object_class->set_property = adapter_set_property;
  object_class->get_property = adapter_get_property;
  object_class->finalize = adapter_finalize;
  g_object_class_install_property (
      object_class, PROP_RENDER_NODE,
      g_param_spec_string ("render-node", "Render node",
                           "DRM render node for linear GBM allocations", NULL,
                           G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (
      object_class, PROP_CPU_CACHED,
      g_param_spec_boolean ("cpu-cached", "CPU cached", "Use MSM coherent cached DMA allocations",
                            FALSE,
                            G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS));
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstBaseTransformClass *transform_class = GST_BASE_TRANSFORM_CLASS (klass);
  gst_element_class_set_static_metadata (
      element_class, "Linear DMA adapter", "Filter/Video",
      "Validate and expose linear RGBA, I420 and NV12 DMA memory", "Mobile NixOS contributors");
  gst_element_class_add_static_pad_template (element_class, &dma_sink_template);
  gst_element_class_add_static_pad_template (element_class, &dma_src_template);
  transform_class->transform_caps = linear_dma_transform_caps;
  transform_class->set_caps = linear_dma_set_caps;
  transform_class->transform_ip = linear_dma_transform_ip;
  transform_class->propose_allocation = linear_dma_propose_allocation;
}

static void
linear_dma_adapter_init (LinearDmaAdapter *self)
{
  gst_base_transform_set_in_place (GST_BASE_TRANSFORM (self), TRUE);
}

static gboolean
plugin_init (GstPlugin *plugin)
{
  return gst_element_register (plugin, "aperturelinear", GST_RANK_NONE,
                               linear_dma_adapter_get_type ());
}

#ifndef PACKAGE
#define PACKAGE "aperture-linear-dma"
#endif
GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR, aperturelinear,
                   "Linear RGBA, I420 and NV12 DMA allocation for camera GPU processing",
                   plugin_init, "0.1", "GPL", PACKAGE, "https://gitlab.gnome.org/GNOME/snapshot")
