"""Run the live panel's mode callbacks and HBM regressions against DSI doubles.

Pass the final patched panel-samsung-amb655uv01.c as the only argument.
"""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


root = Path(__file__).resolve().parents[4]
fixture = root / "pkgs/oneplus8-fingerprint-illumination/test.c"
source = Path(sys.argv[1]).read_text()


def extract(pattern):
    return re.search("^" + pattern + r".*?^\}", source, re.S | re.M)[0]


def function(name):
    return extract(r"static (?:int|void|enum drm_mode_status)\s+samsung_amb655uv01_" + name + r"\(")


mocks = r"""
struct drm_display_info;
struct drm_display_mode {
    int clock, hdisplay, hsync_start, hsync_end, htotal;
    int vdisplay, vsync_start, vsync_end, vtotal, width_mm, height_mm, type;
};
enum drm_mode_status { MODE_OK, MODE_BAD };
#define DRM_MODE_TYPE_DRIVER 1
#define drm_mode_equal(a, b) (!memcmp(a, b, sizeof(*(a))))
#define drm_mode_vrefresh(m) (((m)->clock * 1000 + (m)->htotal * (m)->vtotal / 2) / ((m)->htotal * (m)->vtotal))
struct drm_connector { void *dev; };
static struct drm_display_mode *preferred, *extra;
static struct drm_display_mode copy;
static int drm_connector_helper_get_modes_fixed(struct drm_connector *c, const struct drm_display_mode *m)
{
    assert(!preferred);
    copy = *m;
    preferred = &copy;
    return 1;
}
static struct drm_display_mode *drm_mode_duplicate(void *dev, const struct drm_display_mode *m)
{
    static struct drm_display_mode second;
    second = *m;
    return &second;
}
#define drm_mode_set_name(m) ((void)(m))
#define drm_mode_probed_add(c, m) (extra = (m))
struct mipi_dsi_multi_context { struct mipi_dsi_device *dsi; int accum_err; };
static int scan, writes;
#define mipi_dsi_dcs_write_var_seq_multi(c, cmd, value) do { assert((cmd) == 0x60); scan = (value); writes++; } while (0)
#define mipi_dsi_dcs_write_seq_multi(...) ((void)0)
#define mipi_dsi_dcs_exit_sleep_mode_multi(...) ((void)0)
#define mipi_dsi_dcs_set_column_address_multi(...) ((void)0)
#define mipi_dsi_dcs_set_page_address_multi(...) ((void)0)
#define mipi_dsi_dcs_set_tear_on_multi(...) ((void)0)
#define mipi_dsi_dcs_set_display_on_multi(...) ((void)0)
#define mipi_dsi_msleep(...) ((void)0)
"""
tests = r"""
static void test_refresh(void)
{
    struct drm_connector conn = {0};
    assert(samsung_amb655uv01_get_modes(&ctx.bridge, &conn) == 2);
    assert(preferred && extra && preferred != extra);
    assert(drm_mode_vrefresh(preferred) == 90 && drm_mode_vrefresh(extra) == 60);
    assert(preferred->clock == 243734 && preferred->clock == extra->clock);
    assert(preferred->vtotal == 2418 && extra->vtotal == 3627);
    struct drm_display_mode bad = *extra;
    bad.vtotal++;
    assert(samsung_amb655uv01_mode_valid(&ctx.bridge, NULL, &bad) == MODE_BAD);
    struct drm_display_mode *sequence[] = { preferred, extra, extra, preferred };
    for (unsigned i = 0; i < ARRAY_SIZE(sequence); i++) {
        struct drm_display_mode *m = sequence[i];
        samsung_amb655uv01_mode_set(&ctx.bridge, m, m);
        assert(samsung_amb655uv01_mode_valid(&ctx.bridge, NULL, preferred) == MODE_OK);
        assert(samsung_amb655uv01_mode_valid(&ctx.bridge, NULL, extra) == MODE_OK);
        assert(writes == (int)i);
        mutex_lock(&ctx.dsi_lock);
        assert(samsung_amb655uv01_on(&ctx) == 0);
        mutex_unlock(&ctx.dsi_lock);
        assert(scan == (m == preferred ? 0x10 : 0x00));
        assert(writes == (int)i + 1);
    }
}
"""
parts = [
    mocks,
    extract("struct samsung_amb655uv01 ") + ";",
    extract(r"static const struct drm_display_mode samsung_amb655uv01_modes") + ";",
]
parts += [function(n) for n in (
    "set_brightness_locked", "hbm_stop_locked", "hbm_timeout", "hbm_get", "hbm_set",
    "unprepare", "bl_update_status", "bl_get_brightness", "hbm_cleanup",
    "get_modes", "mode_valid", "mode_set", "on",
)]
code = re.sub(r"\b(dr[m]_)?panel\b", lambda m: (m[1] or "") + "bridge", fixture.read_text())
code = code.replace("/* PANEL_SOURCE */", "\n".join(parts))
entry = "int main(void)\n{"
code = code.replace(entry, tests + entry + "\n\tfresh();\n\ttest_refresh();")
assert "test_refresh();" in code
with tempfile.TemporaryDirectory(dir=os.environ.get("NIX_BUILD_TOP", "/tmp")) as td:
    exe = Path(td) / "test"
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-Wno-sign-compare", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                    "-x", "c", "-", "-o", exe], input=code, text=True, check=True)
    subprocess.run([exe], check=True)
