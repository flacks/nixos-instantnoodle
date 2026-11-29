"""Exercise the encoder's menu and HFI property translation with synthetic caps."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

source = Path(sys.argv[1])
helpers = (source / "helpers.c").read_text()
core = (source / "core.h").read_text()
ctrls = (source / "venc_ctrls.c").read_text()
routines = helpers[
    helpers.index("struct id_mapping {") : helpers.index(
        "EXPORT_SYMBOL_GPL(venus_helper_set_profile_level)"
    )
]
routines = re.sub(r"^EXPORT_SYMBOL_GPL\(.*?\);$", "", routines, flags=re.M)
lookup = core[
    core.index(
        "static inline struct hfi_plat_caps *\nvenus_caps_by_codec("
    ) : core.index("static inline bool\nis_fw_rev_or_newer")
]
menu = re.search(
    r"V4L2_CID_MPEG_VIDEO_H264_LEVEL,\s*(.*?),\s*0, V4L2_MPEG_VIDEO_H264_LEVEL_1_0",
    ctrls,
    re.S,
)[1]
headers = (source / "hfi_helper.h").read_text() + (source / "hfi.h").read_text()
constants = re.findall(
    r"^#define\s+((?:HFI_|VIDC_)\w+)\s+(0x[\da-fA-F]+|\d+)\s*$", headers, re.M
)
program = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <linux/videodev2.h>
typedef uint32_t u32;
#define U32_MAX UINT32_MAX
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
struct hfi_profile_level { u32 profile, level; };
struct hfi_plat_caps { u32 codec, domain, num_pl; struct hfi_profile_level pl[2]; };
struct venus_core { u32 codecs_count; struct hfi_plat_caps caps[2]; };
struct venus_inst { u32 hfi_codec; struct venus_core *core; };
union hfi_get_property { struct hfi_profile_level profile_level; };
static struct hfi_profile_level sent;
static unsigned int sends;
"""
program += "".join(f"#define {key} {value}\n" for key, value in constants)
program += r"""
static int hfi_session_set_property(struct venus_inst *inst, u32 type, void *v)
{
    assert(inst->hfi_codec == HFI_VIDEO_CODEC_H264 && type == HFI_PROPERTY_PARAM_PROFILE_LEVEL_CURRENT);
    sent = *(struct hfi_profile_level *)v;
    sends++;
    return 0;
}
static int hfi_session_get_property(struct venus_inst *inst, u32 type, union hfi_get_property *v)
{
    assert(inst->hfi_codec == HFI_VIDEO_CODEC_H264 && type == HFI_PROPERTY_PARAM_PROFILE_LEVEL_CURRENT);
    v->profile_level = sent;
    return 0;
}
"""
program += lookup + routines
program += "static u32 menu_max(struct venus_inst *inst) { return " + menu + "; }\n"
program += r"""
int main(void)
{
    struct venus_core core = {0};
    struct venus_inst inst = { HFI_VIDEO_CODEC_H264, &core };
    u32 profile, level;
    assert(menu_max(&inst) == V4L2_MPEG_VIDEO_H264_LEVEL_5_1);
    core.codecs_count = 2;
    core.caps[0] = (struct hfi_plat_caps){ HFI_VIDEO_CODEC_H264, VIDC_SESSION_TYPE_DEC, 1,
        {{ HFI_H264_PROFILE_HIGH, HFI_H264_LEVEL_52 }} };
    core.caps[1] = (struct hfi_plat_caps){ HFI_VIDEO_CODEC_H264, VIDC_SESSION_TYPE_ENC, 2,
        {{ HFI_H264_PROFILE_HIGH, HFI_H264_LEVEL_51 }, { HFI_H264_PROFILE_MAIN, HFI_H264_LEVEL_51 }} };
    assert(menu_max(&inst) == V4L2_MPEG_VIDEO_H264_LEVEL_5_1);
    assert(venus_helper_set_profile_level(&inst, V4L2_MPEG_VIDEO_H264_PROFILE_HIGH,
                                          V4L2_MPEG_VIDEO_H264_LEVEL_5_2) == -EINVAL);
    assert(!sends);
    core.caps[1].pl[0].level = HFI_H264_LEVEL_52;
    assert(menu_max(&inst) == V4L2_MPEG_VIDEO_H264_LEVEL_5_2);
    assert(venus_helper_set_profile_level(&inst, V4L2_MPEG_VIDEO_H264_PROFILE_MAIN,
                                          V4L2_MPEG_VIDEO_H264_LEVEL_5_2) == -EINVAL);
    assert(!sends);
    for (u32 l = V4L2_MPEG_VIDEO_H264_LEVEL_5_1; l <= V4L2_MPEG_VIDEO_H264_LEVEL_5_2; ++l) {
        assert(!venus_helper_set_profile_level(&inst, V4L2_MPEG_VIDEO_H264_PROFILE_HIGH, l));
        assert(sent.level == (l == V4L2_MPEG_VIDEO_H264_LEVEL_5_2 ? HFI_H264_LEVEL_52 : HFI_H264_LEVEL_51));
        assert(sent.profile == HFI_H264_PROFILE_HIGH);
        assert(!venus_helper_get_profile_level(&inst, &profile, &level));
        assert(profile == V4L2_MPEG_VIDEO_H264_PROFILE_HIGH && level == l);
    }
    assert(sends == 2);
    puts("Venus H.264 level 5.1/5.2 menu, per-profile capability and HFI round trips passed");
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
