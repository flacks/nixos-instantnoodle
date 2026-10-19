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
	u32 fps;
};
#define HFI_PROPERTY_CONFIG_FRAME_RATE 0x2001
#define HFI_PROPERTY_PARAM_VENC_DISABLE_RC_TIMESTAMP 0x2005027
#define HFI_BUFFER_OUTPUT 2
struct hfi_framerate { u32 buffer_type, framerate; };
struct hfi_enable { u32 enable; };
#define HFI_STUB(name) struct name { u32 unused; }
HFI_STUB(hfi_intra_period);
HFI_STUB(hfi_bitrate);
HFI_STUB(hfi_idr_period);
HFI_STUB(hfi_quantization);
HFI_STUB(hfi_quantization_range);
HFI_STUB(hfi_quantization_range_v2);
HFI_STUB(hfi_ltr_mode);
HFI_STUB(hfi_intra_refresh);

static unsigned int calls, fail_at;
static int venus_helper_set_work_mode(struct venus_inst *inst)
{
	(void)inst;
	assert(calls++ == 0);
	return calls == fail_at ? -EIO : 0;
}

static int hfi_session_set_property(struct venus_inst *inst, u32 property,
				    const void *data)
{
	if (calls == 1) {
		const struct hfi_framerate *rate = data;

		assert(property == HFI_PROPERTY_CONFIG_FRAME_RATE);
		assert(rate->buffer_type == HFI_BUFFER_OUTPUT);
		assert(rate->framerate == inst->fps * 65536);
	} else {
		const struct hfi_enable *enable = data;

		assert(calls == 2);
		assert(property == HFI_PROPERTY_PARAM_VENC_DISABLE_RC_TIMESTAMP);
		assert(enable->enable == 1);
	}
	return ++calls == fail_at ? -EIO : 0;
}

#include "entry.inc"

int main(void)
{
	const u32 codecs[] = { V4L2_PIX_FMT_H264, V4L2_PIX_FMT_HEVC, V4L2_PIX_FMT_VP8 };
	const u32 rates[] = { 15, 24, 25, 30, 60 };
	unsigned int checks = 0;

	for (unsigned int c = 0; c < sizeof(codecs) / sizeof(codecs[0]); c++) {
		for (unsigned int f = 0; f < sizeof(rates) / sizeof(rates[0]); f++) {
			for (fail_at = 0; fail_at <= 3; fail_at++) {
				struct venus_format format = { codecs[c] };
				struct venus_inst inst = { .fmt_cap = &format, .fps = rates[f] };

				inst.controls.enc.profile.h264 = V4L2_MPEG_VIDEO_H264_PROFILE_HIGH;
				inst.controls.enc.h264_entropy_mode = V4L2_MPEG_VIDEO_H264_ENTROPY_MODE_CABAC;
				calls = 0;
				assert(venc_set_properties(&inst) == (fail_at ? -EIO : 0));
				assert(calls == (fail_at ? fail_at : 3));
				checks++;
			}
		}
	}
	printf("Venus rate-control properties: %u codec/rate/failure cases pass\n", checks);
	return 0;
}
