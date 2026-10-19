/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <linux/videodev2.h>

struct venus_core { unsigned long sys_error; };
struct venus_inst {
	struct venus_core *core;
	int lock, enc_state, session_error;
	unsigned int streamon_out, streamon_cap, sequence_cap, registeredbufs;
};
struct vb2_queue { struct venus_inst *drv_priv; unsigned int type; };
struct vb2_buffer { struct vb2_queue *vb2_queue; unsigned int payload; };
struct vb2_v4l2_buffer {
	struct vb2_buffer vb2_buf;
	unsigned int sequence, field;
};
enum { VB2_BUF_STATE_DONE, VB2_BUF_STATE_ERROR };
static unsigned int queued, completed, stops, aborted, step, fail_at;

static struct venus_inst *vb2_get_drv_priv(struct vb2_queue *q)
{
	return q->drv_priv;
}

static struct vb2_v4l2_buffer *to_vb2_v4l2_buffer(struct vb2_buffer *vb)
{
	return (struct vb2_v4l2_buffer *)vb;
}

static void mutex_lock(int *lock) { assert(!(*lock)++); }
static void mutex_unlock(int *lock) { assert((*lock)-- == 1); }
static bool test_bit(unsigned int bit, unsigned long *value)
{
	return (*value & (1ul << bit)) != 0;
}
#define INIT_LIST_HEAD(head) (*(head) = 0)

static int firmware_operation(struct venus_inst *inst)
{
	assert(inst->lock == 1);
	return ++step == fail_at ? -EIO : 0;
}
static int hfi_session_stop(struct venus_inst *inst)
{
	stops++;
	return firmware_operation(inst);
}
#define hfi_session_unload_res firmware_operation
#define venus_helper_unregister_bufs firmware_operation
#define venus_helper_intbufs_free firmware_operation
#define hfi_session_deinit firmware_operation
static void hfi_session_abort(struct venus_inst *inst)
{
	assert(inst->lock == 1);
	aborted++;
}
static void locked_operation(struct venus_inst *inst)
{
	assert(inst->lock == 1);
}
#define venus_helper_free_dpb_bufs locked_operation
#define venus_pm_load_scale locked_operation
#define venus_pm_release_core locked_operation
static void venus_helper_buffers_done(struct venus_inst *inst,
				      unsigned int type, unsigned int state)
{
	assert(inst->lock == 1);
	assert(type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE ||
	       type == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
	assert(state == VB2_BUF_STATE_ERROR);
}
static void venc_pm_get_put(struct venus_inst *inst) { assert(!inst->lock); }
static void vb2_set_plane_payload(struct vb2_buffer *vb,
				 unsigned int plane, unsigned int size)
{
	assert(plane == 0);
	vb->payload = size;
}
static void v4l2_m2m_buf_done(struct vb2_v4l2_buffer *vb, unsigned int state)
{
	assert(vb->vb2_buf.vb2_queue->drv_priv->lock == 1);
	assert(state == VB2_BUF_STATE_DONE);
	completed++;
}
static void venus_helper_vb2_buf_queue(struct vb2_buffer *vb)
{
	assert(vb->vb2_queue->drv_priv->lock == 1);
	queued++;
}

#include "entry.inc"

static void queue_pair(struct vb2_queue *capture, struct vb2_queue *output)
{
	struct vb2_v4l2_buffer a = { .vb2_buf.vb2_queue = capture };
	struct vb2_v4l2_buffer b = { .vb2_buf.vb2_queue = output };

	queued = completed = 0;
	venc_vb2_buf_queue(&a.vb2_buf);
	venc_vb2_buf_queue(&b.vb2_buf);
}

int main(void)
{
	unsigned int checks = 0;

	for (unsigned int order = 0; order < 2; order++) {
		for (int state = VENUS_ENC_STATE_INIT; state <= VENUS_ENC_STATE_DRAIN; state++) {
			for (fail_at = 0; fail_at <= 5; fail_at++) {
				struct venus_core core = { 0 };
				struct venus_inst inst = {
					.core = &core, .enc_state = state,
					.streamon_out = 1, .streamon_cap = 1,
				};
				struct vb2_queue capture = { &inst, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
				struct vb2_queue output = { &inst, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };

				/* A drain without STREAMOFF must keep its existing behavior. */
				queue_pair(&capture, &output);
				assert(queued == (state == VENUS_ENC_STATE_STOPPED ? 0u : 2u));
				assert(completed == (state == VENUS_ENC_STATE_STOPPED ? 2u : 0u));
				step = stops = aborted = 0;
				driver_stop(order ? &capture : &output);
				driver_stop(order ? &output : &capture);
				assert(!inst.lock && !inst.streamon_out && !inst.streamon_cap);
				assert(stops == 1 && aborted == (fail_at ? 1u : 0u));
				/* vb2 submits queued buffers before calling start_streaming. */
				queue_pair(&capture, &output);
				if (queued != 2 || completed != 0) {
					fprintf(stderr, "Restart lost queued buffers: state %d, order %u\n",
						state, order);
					return 1;
				}
				checks++;
			}
		}
	}
	printf("Venus restart: %u state/order/teardown-failure cases pass\n", checks);
	return 0;
}
