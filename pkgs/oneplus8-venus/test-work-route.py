"""Compile the SM8250 work-route selection and VPP clock calculation."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1])
encoder = (source / "venc.c").read_text()
pm = (source / "pm_helpers.c").read_text()
route = encoder[
    encoder.index("static int venc_set_work_route(") : encoder.index(
        "static int venc_start_streaming(",
        encoder.index("static int venc_set_work_route("),
    )
]
load = pm[pm.index("static u64 vpp_load(") : pm.index("static void\nmin_loaded_core(")]
frequency = pm[
    pm.index("static unsigned long calculate_inst_freq(") : pm.index(
        "static int load_scale_v4("
    )
]
clock = pm[
    pm.index("static int core_clks_set_rate(") : pm.index("static int vcodec_clks_get(")
]
assert encoder.index("ret = venc_set_work_route(inst)") < encoder.index(
    "ret = venus_pm_acquire_core(inst)"
)
assert 'devm_pm_opp_set_clkname(dev, IS_IRIS2(core) ? "vcodec0_core" : "core")' in pm
program = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <linux/videodev2.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define DIV_ROUND_UP_ULL(a, b) (((a) + (b) - 1) / (b))
#define max(a,b) ((a) > (b) ? (a) : (b))
#define HFI_PROPERTY_PARAM_WORK_ROUTE 0x1017
#define IS_IRIS2(c) ((c)->iris2)
#define VENUS_LOW_POWER 1
#define VIDC_SESSION_TYPE_ENC 1
#define INST_START 3
struct venus_resources { unsigned int num_vpp_pipes, vcodec_clks_num; };
struct venus_core { bool iris2; struct venus_resources *res; void *dev, *vcodec_clks[2], *vcodec0_clks[1], *vcodec1_clks[1]; };
struct hfi_video_work_route { u32 video_work_route; };
struct venc_controls { u32 multi_slice_mode, rc_enable, bitrate_mode, num_b_frames, bitrate; };
struct fmt { u32 pixfmt; };
struct venus_inst {
    struct venus_core *core;
    struct { struct venc_controls enc; } controls;
    struct { u32 work_route, low_power_freq, vpp_freq, vsp_freq; } clk_data;
    struct fmt *fmt_cap;
    u32 width, height, fps, state, session_type, flags;
};
static int prop_error, prop_calls, opp_calls, clock_calls;
static u32 sent_route;
static int hfi_session_set_property(struct venus_inst *inst, u32 id, struct hfi_video_work_route *route)
{
    assert(IS_IRIS2(inst->core) && id == HFI_PROPERTY_PARAM_WORK_ROUTE);
    prop_calls++;
    sent_route = route->video_work_route;
    return prop_error;
}
static u32 load_per_instance(struct venus_inst *inst)
{
    return ((inst->width + 15) / 16) * ((inst->height + 15) / 16) * inst->fps;
}
static int dev_pm_opp_set_rate(void *dev, unsigned long rate) { opp_calls++; return 0; }
static int clk_set_rate(void *clk, unsigned long rate) { clock_calls++; return 0; }
"""
program += route + load + frequency + clock
program += r"""
int main(void)
{
    struct venus_resources res = { .num_vpp_pipes = 4 };
    struct venus_core core = { .iris2 = true, .res = &res };
    struct fmt fmt = { V4L2_PIX_FMT_H264 };
    struct venus_inst inst = { .core = &core, .fmt_cap = &fmt, .width = 3840, .height = 2160,
        .clk_data = { .vpp_freq = 675, .low_power_freq = 320, .vsp_freq = 25 },
        .controls.enc = { .bitrate = 6000000 }, .state = INST_START, .fps = 60, .session_type = VIDC_SESSION_TYPE_ENC };
    prop_error = -EIO;
    assert(venc_set_work_route(&inst) == -EIO && !inst.clk_data.work_route);
    assert(vpp_load(&inst, 1944000, 675) == 1312200000);
    prop_error = 0;
    assert(!venc_set_work_route(&inst) && sent_route == 4 && inst.clk_data.work_route == 4);
    assert(vpp_load(&inst, 1944000, 675) == 328050000);
    assert(calculate_inst_freq(&inst, 0) == 347897025);
    inst.flags = VENUS_LOW_POWER;
    assert(calculate_inst_freq(&inst, 0) == 164928960);
    inst.flags = 0;
    fmt.pixfmt = V4L2_PIX_FMT_HEVC;
    assert(!venc_set_work_route(&inst) && sent_route == 4);
    inst.controls.enc.multi_slice_mode = V4L2_MPEG_VIDEO_MULTI_SLICE_MODE_MAX_BYTES;
    assert(!venc_set_work_route(&inst) && sent_route == 1);
    inst.controls.enc.multi_slice_mode = 0; fmt.pixfmt = V4L2_PIX_FMT_VP8;
    assert(!venc_set_work_route(&inst) && sent_route == 1);
    inst.controls.enc.rc_enable = 1; inst.controls.enc.bitrate_mode = V4L2_MPEG_VIDEO_BITRATE_MODE_CBR;
    fmt.pixfmt = V4L2_PIX_FMT_H264; inst.width = 640; inst.height = 480;
    assert(!venc_set_work_route(&inst) && sent_route == 1);
    inst.width = 1920; inst.height = 1080;
    assert(!venc_set_work_route(&inst) && sent_route == 4);
    assert(!core_clks_set_rate(&core, 366000000) && opp_calls == 1 && clock_calls == 0);
    int calls = prop_calls;
    core.iris2 = false; inst.clk_data.work_route = 0;
    assert(!venc_set_work_route(&inst) && prop_calls == calls && !inst.clk_data.work_route);
    assert(!core_clks_set_rate(&core, 366000000) && opp_calls == 2 && clock_calls == 2);
    puts("Venus SM8250 work route, firmware rejection, per-pipe workload and OPP clock tests passed");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "check"
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=gnu11",
            "-Wall",
            "-Werror",
            "-x",
            "c",
            "-",
            "-o",
            str(exe),
        ],
        input=program,
        text=True,
        check=True,
    )
    subprocess.run([str(exe)], check=True)
