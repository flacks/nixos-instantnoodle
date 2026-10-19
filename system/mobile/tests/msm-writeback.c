/* SPDX-License-Identifier: GPL-2.0-only */
/* Included in the framebuffer harness after extracting the real call chain. */
#define DPU_ERROR(...) ((void)0)
#define DPU_DEBUG(...) ((void)0)
#define MDP_PLANE_PLANAR 1
#define C1_B_Cb 1
#define swap(a, b) do { uint64_t tmp = (a); (a) = (b); (b) = tmp; } while (0)

struct msm_format { int num_planes, fetch_type, element[4]; };
struct dpu_hw_wb_cfg {
	struct {
		uint64_t plane_addr[4];
		int width, height, num_planes;
	} dest;
};
struct drm_writeback_job;
struct drm_writeback_connector;
struct drm_encoder { int unused; };
struct dpu_encoder_phys {
	struct {
		/* PREPARE RETURN TYPE */ (*prepare_wb_job)(struct dpu_encoder_phys *,
							struct drm_writeback_job *);
		void (*cleanup_wb_job)(struct dpu_encoder_phys *, struct drm_writeback_job *);
	} ops;
};
struct dpu_encoder_phys_wb {
	struct dpu_encoder_phys base;
	struct drm_writeback_job *wb_job;
	struct drm_writeback_connector *wb_conn;
	struct dpu_hw_wb_cfg wb_cfg;
};
struct dpu_encoder_virt {
	struct drm_encoder base;
	int num_phys_encs;
	struct dpu_encoder_phys *phys_encs[2];
};
struct drm_connector_helper_funcs {
	int (*prepare_writeback_job)(struct drm_writeback_connector *, struct drm_writeback_job *);
	void (*cleanup_writeback_job)(struct drm_writeback_connector *, struct drm_writeback_job *);
};
struct drm_writeback_connector {
	struct { const struct drm_connector_helper_funcs *helper_private; } base;
};
struct dpu_wb_connector {
	struct drm_writeback_connector base;
	struct drm_encoder *wb_enc;
};
struct drm_writeback_job {
	struct drm_framebuffer *fb;
	struct drm_writeback_connector *connector;
	bool prepared;
};
#define to_dpu_encoder_phys_wb(p) ((struct dpu_encoder_phys_wb *)(p))
#define to_dpu_encoder_virt(p) ((struct dpu_encoder_virt *)(p))
#define to_dpu_wb_conn(p) ((struct dpu_wb_connector *)(p))

static int fail_sizes, size_calls;

static const struct msm_format *msm_framebuffer_format(struct drm_framebuffer *f)
{
	static const struct msm_format fmt = { .num_planes = 1 };
	(void)f;
	return &fmt;
}

static int dpu_format_populate_plane_sizes(struct drm_framebuffer *f, void *layout)
{
	(void)f;
	(void)layout;
	return ++size_calls == fail_sizes ? -EINVAL : 0;
}

static void dpu_format_populate_addrs(struct drm_framebuffer *f, void *layout)
{
	(void)layout;
	assert(to_msm_framebuffer(f)->iova[0]);
}

/* PHYSICAL CALLBACKS */
/* ENCODER CALLBACKS */
/* CONNECTOR CALLBACKS */
/* DRM CALLBACKS */

static int writeback_test(void)
{
	struct dpu_encoder_phys_wb physical[2] = {0};
	struct dpu_encoder_virt enc = { .num_phys_encs = 2 };
	const struct drm_connector_helper_funcs ops = {
		.prepare_writeback_job = dpu_wb_conn_prepare_job,
		.cleanup_writeback_job = dpu_wb_conn_cleanup_job,
	};
	struct dpu_wb_connector conn = { .base.base.helper_private = &ops, .wb_enc = &enc.base };
	struct drm_writeback_job job = { .fb = &fb.base, .connector = &conn.base };
	int ret;

	for (int i = 0; i < 2; i++) {
		physical[i].base.ops.prepare_wb_job = dpu_encoder_phys_wb_prepare_wb_job;
		physical[i].base.ops.cleanup_wb_job = dpu_encoder_phys_wb_cleanup_wb_job;
		enc.phys_encs[i] = &physical[i].base;
	}
	/* Failed first pin, then failed layout on either physical encoder. */
	for (int failure = 0; failure < 3; failure++) {
		fail_plane = failure == 0 ? 0 : -1;
		fail_sizes = failure;
		size_calls = 0;
		ret = drm_writeback_prepare_job(&job);
		if (ret != (failure ? -EINVAL : -ENOMEM) || job.prepared ||
		    fb.prepare_count || fb.iova[0] || objects[0].refs || objects[0].pins ||
		    physical[0].wb_job || physical[1].wb_job) {
			fprintf(stderr, "Writeback failure %d published/leaked a job: ret=%d prepared=%d count=%u\n",
				failure, ret, job.prepared, (unsigned int)fb.prepare_count);
			return 1;
		}
	}
	/* A valid job remains usable after each rejected attempt. */
	fail_sizes = 0;
	size_calls = 0;
	assert(!drm_writeback_prepare_job(&job) && job.prepared);
	assert(fb.prepare_count == 2 && fb.iova[0]);
	assert(physical[0].wb_job == &job && physical[1].wb_job == &job);
	ops.cleanup_writeback_job(&conn.base, &job);
	assert(!fb.prepare_count && !fb.iova[0] && !objects[0].pins && !objects[0].refs);
	assert(!physical[0].wb_job && !physical[1].wb_job);
	return 0;
}
