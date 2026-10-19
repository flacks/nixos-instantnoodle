/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <linux/videodev2.h>

typedef uint32_t u32;
struct venc_controls {
	struct { u32 h264; } profile;
	u32 h264_entropy_mode;
};
struct venus_format { u32 pixfmt; };
struct venus_inst {
	struct { struct venc_controls enc; } controls;
	struct venus_format *fmt_cap;
};
/* These declarations are unused before the first firmware operation. */
#define HFI_STUB(name) struct name { u32 unused; }
HFI_STUB(hfi_intra_period);
HFI_STUB(hfi_framerate);
HFI_STUB(hfi_bitrate);
HFI_STUB(hfi_idr_period);
HFI_STUB(hfi_quantization);
HFI_STUB(hfi_quantization_range);
HFI_STUB(hfi_quantization_range_v2);
HFI_STUB(hfi_enable);
HFI_STUB(hfi_ltr_mode);
HFI_STUB(hfi_intra_refresh);
static unsigned int firmware_calls;
static int venus_helper_set_work_mode(struct venus_inst *inst)
{
	(void)inst;
	firmware_calls++;
	return -EIO;
}
#include "entry.inc"

struct control { u32 id; int val; };
static int set_control(struct venus_inst *inst, u32 id, int value)
{
	struct venc_controls *ctr = &inst->controls.enc;
	struct control value_ctrl = { id, value };
	struct control *ctrl = &value_ctrl;

	switch (ctrl->id) {
#include "setters.inc"
	default:
		return -EINVAL;
	}
	return 0;
}

int main(void)
{
	const u32 profiles[] = {
		V4L2_MPEG_VIDEO_H264_PROFILE_BASELINE,
		V4L2_MPEG_VIDEO_H264_PROFILE_CONSTRAINED_BASELINE,
		V4L2_MPEG_VIDEO_H264_PROFILE_MAIN,
		V4L2_MPEG_VIDEO_H264_PROFILE_HIGH,
		V4L2_MPEG_VIDEO_H264_PROFILE_STEREO_HIGH,
		V4L2_MPEG_VIDEO_H264_PROFILE_MULTIVIEW_HIGH,
	};
	const u32 codecs[] = { V4L2_PIX_FMT_H264, V4L2_PIX_FMT_HEVC, V4L2_PIX_FMT_VP8 };
	unsigned int checks = 0;

	for (unsigned int c = 0; c < sizeof(codecs) / sizeof(codecs[0]); c++) {
		for (unsigned int p = 0; p < sizeof(profiles) / sizeof(profiles[0]); p++) {
			for (int entropy = 0; entropy <= 1; entropy++) {
				for (int order = 0; order <= 1; order++) {
					struct venus_format format = { codecs[c] };
					struct venus_inst inst = { .fmt_cap = &format };
					struct control controls[] = {
						{ V4L2_CID_MPEG_VIDEO_H264_PROFILE, profiles[p] },
						{ V4L2_CID_MPEG_VIDEO_H264_ENTROPY_MODE, entropy },
					};
					int invalid = codecs[c] == V4L2_PIX_FMT_H264 && p < 2 &&
						entropy == V4L2_MPEG_VIDEO_H264_ENTROPY_MODE_CABAC;

					inst.controls.enc.profile.h264 = V4L2_MPEG_VIDEO_H264_PROFILE_HIGH;
					inst.controls.enc.h264_entropy_mode = V4L2_MPEG_VIDEO_H264_ENTROPY_MODE_CABAC;
					firmware_calls = 0;
					assert(!set_control(&inst, controls[order].id, controls[order].val));
					assert(!set_control(&inst, controls[1 - order].id, controls[1 - order].val));
					assert(inst.controls.enc.profile.h264 == profiles[p]);
					assert(inst.controls.enc.h264_entropy_mode == (u32)entropy);
					assert(!firmware_calls);
					assert(venc_set_properties(&inst) == (invalid ? -EINVAL : -EIO));
					assert(firmware_calls == (invalid ? 0U : 1U));
					if (invalid) {
						assert(!set_control(&inst, V4L2_CID_MPEG_VIDEO_H264_PROFILE,
								    V4L2_MPEG_VIDEO_H264_PROFILE_HIGH));
						assert(venc_set_properties(&inst) == -EIO);
						assert(firmware_calls == 1);
					}
					checks++;
				}
			}
		}
	}
	printf("Venus final control validation: %u codec/profile/entropy/order cases pass\n", checks);
	return 0;
}
