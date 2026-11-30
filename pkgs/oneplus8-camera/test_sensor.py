"""Check mode tables, frame timing and fault cleanup in the real sensor code."""

from hashlib import sha256
from pathlib import Path
import re
import subprocess
import tempfile


def check(path):
    source = path.read_text()
    # Each digest covers all ordered address/value writes, including repeated writes.
    # The 4000x2256 table uses mode 3 with the centered digital crop below.
    modes = (
        (
            (4000, 3000),
            (7872, 3695),
            (2, 0, 0),
            "5e07f3fe5c64b6f187944bb868b6ae2164300c8694cedf3227091e78ff2ba650",
        ),
        (
            (4000, 2256),
            (7872, 3072),
            (2, 0, 372),
            "c1a7e2266daa71e36ce9db6291d5748b3fbe4073917ec31dfa342c0c45c93ff5",
        ),
        (
            (2000, 1128),
            (5376, 1190),
            (4, 744, 0),
            "35830641d024624f93b5e2c567c6a8fdd8b25be82a164f724f2ce6b35209fb3c",
        ),
    )
    for (w, h), (line, frame), (binning, top, offset), digest in modes:
        table = source.split(f"mode_{w}x{h}_regs[] = {{", 1)[1].split("};", 1)[0]
        writes = [
            (int(a, 16), int(b, 16))
            for a, b in re.findall(r"\{ (0x[0-9a-f]+), (0x[0-9a-f]+) \}", table)
        ]
        data = b"".join(a.to_bytes(2, "big") + bytes([b]) for a, b in writes)
        assert sha256(data).hexdigest() == digest
        regs = dict(writes)

        def word(address):
            return regs[address] * 256 + regs[address + 1]

        assert word(0x034C) == word(0x040C) == w and word(0x034E) == word(0x040E) == h
        assert word(0x0342) == line and word(0x0340) == frame
        assert word(0x0346) == top and word(0x040A) == offset
        assert (top + offset * binning) * 2 + h * binning == 6000
        assert regs[0x0112] == regs[0x0113] == 10
        assert regs[0x0900] == 1 and regs[0x0901] == binning * 0x11
        assert regs[0x0114] == 2  # Three trios.
    # Compare the effective ordered register values with factory mode 3.
    crop_table = source.split("full_field_crop_regs[] = {", 1)[1].split("};", 1)[0]
    wide_table = source.split("mode_4000x2256_regs[] = {", 1)[1].split("};", 1)[0]
    pairs = r"\{ (0x[0-9a-f]+), (0x[0-9a-f]+) \}"
    crop = dict(re.findall(pairs, crop_table))
    wide = re.findall(pairs, wide_table)
    assert len(crop) == 6 and crop.keys() <= dict(wide).keys()
    full = b"".join(int(a, 16).to_bytes(2, "big") + bytes([int(crop.get(a, v), 16)])
                    for a, v in wide)
    assert sha256(full).hexdigest() == "8cd7fa7d6d47781cd0dd3d7c0f683be475c9df84a3ac1923e4dd57a7704ffa78"
    timing_types = source[
        source.index("struct imx586_reg {") : source.index("enum imx586_supply")
    ]
    tables = source[
        source.index(
            "static const struct imx586_reg mode_4000x3000_regs"
        ) : source.index("/**\n * to_imx586()")
    ]
    timing = source[
        source.index("static struct v4l2_fract imx586_interval(") : source.index(
            "static int imx586_get_frame_interval("
        )
    ]
    power = source.split("enum imx586_supply", 1)[1]
    power = "enum imx586_supply" + power.split("/**\n * struct imx586 -", 1)[0]
    harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#define BIT(n) (1UL << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define dev_err(...) ((void)0)
#define DIV64_U64_ROUND_CLOSEST(n, d) (((n) + (d) / 2) / (d))
#define clamp_t(type, v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define U16_MAX UINT16_MAX
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
struct v4l2_rect { int left, top, width, height; };
struct v4l2_fract { u32 numerator, denominator; };
static u32 gcd(u32 a, u32 b) { return b ? gcd(b, a % b) : a; }
struct device { int unused; };
struct i2c_client { struct device dev; };
struct regulator { int enabled, load, low, high; };
struct gpio_desc { int value; };
struct clk { int enabled; };
static int calls, fail_at;
static int fault(void) { return ++calls == fail_at ? -EIO : 0; }
static int regulator_set_voltage(struct regulator *r, int low, int high)
{
    if (fault()) return -EIO;
    r->low = low; r->high = high; return 0;
}
static int regulator_set_load(struct regulator *r, int load)
{
    if (fault()) return -EIO;
    r->load = load; return 0;
}
static int regulator_enable(struct regulator *r)
{
    if (fault()) return -EIO;
    assert(!r->enabled); r->enabled++; return 0;
}
static int regulator_disable(struct regulator *r)
{
    if (fault()) return -EIO;
    assert(r->enabled == 1); r->enabled--; return 0;
}
static int clk_prepare_enable(struct clk *c)
{
    if (fault()) return -EIO;
    assert(!c->enabled); c->enabled++; return 0;
}
static void clk_disable_unprepare(struct clk *c)
{
    assert(c->enabled == 1); c->enabled--;
}
static void gpiod_set_value_cansleep(struct gpio_desc *g, int value) { g->value = value; }
static void usleep_range(int min, int max) { (void)min; (void)max; }
"""
    harness += timing_types + tables + timing + power + r"""
static void check_intervals(void)
{
    const int requested_fps[] = { 60, 30, 25, 24, 15 };
    const u32 expected[][5] = {
        { 3695, 3707, 4449, 4634, 7415 },
        { 3073, 6146, 7376, 7683, 12293 },
        { 4762, 9524, 11429, 11905, 19048 },
    };
    const u64 output_rates[] = { 577650000, 975360000, 724110000 };
    assert(ARRAY_SIZE(supported_modes) == ARRAY_SIZE(expected));
    const struct imx586_mode *base = &supported_modes[0];
    struct imx586_mode legacy = *base;
    legacy.fast_mode = NULL;
    assert(imx586_mode_for_interval(&legacy, (struct v4l2_fract){1, 60}) == &legacy);
    assert(imx586_mode_for_interval(base, (struct v4l2_fract){1, 30}) == base);
    assert(imx586_mode_for_interval(base, imx586_interval(base, base->frame_length)) == base);
    assert(imx586_mode_for_interval(base, (struct v4l2_fract){1, 60}) == &full_field_60);
    assert(imx586_frame_length(&full_field_60, (struct v4l2_fract){1, 60}) == 3073);
    assert(full_field_60.reg_list.regs == supported_modes[1].reg_list.regs);
    assert(full_field_60.crop_regs.regs == full_field_crop_regs);
    assert(full_field_60.crop_regs.num_of_regs == 6);
    assert(full_field_60.width == 4000 && full_field_60.height == 3000);
    assert(full_field_60.link_freq_idx == 1 && full_field_60.max_fps == 60);

    for (unsigned m = 0; m < ARRAY_SIZE(supported_modes); ++m) {
        const struct imx586_mode *mode = &supported_modes[m];
        assert(link_freq[mode->link_freq_idx] == output_rates[m] * 70 / 96);
        assert(mode->max_fps == (m == 0 ? 30 : 60));
        assert(mode->crop.height + 2 * mode->crop.top == 6000);
        for (unsigned i = 0; i < ARRAY_SIZE(requested_fps); ++i) {
            struct v4l2_fract interval = { 1, requested_fps[i] };
            u32 lines = imx586_frame_length(mode, interval);
            assert(lines == expected[m][i]);
            interval = imx586_interval(mode, lines);
            assert(imx586_frame_length(mode, interval) == lines);
        }
        assert(imx586_frame_length(mode, (struct v4l2_fract){ UINT32_MAX, 1 }) == U16_MAX);
        assert(imx586_frame_length(mode, (struct v4l2_fract){ 1, UINT32_MAX }) == mode->frame_length);
    }
}

static void run_cycle(int failure)
{
    struct regulator supplies[REAR_NUM_SUPPLIES] = {0};
    struct gpio_desc reset = {1}, vana = {0}, vana2 = {0};
    struct clk clock = {0};
    struct i2c_client client = {0};
    struct imx586_power p = {.reset = &reset, .vana = &vana, .vana2 = &vana2, .clock = &clock};

    for (unsigned i = 0; i < ARRAY_SIZE(supplies); i++) p.supplies[i] = &supplies[i];
    calls = 0; fail_at = failure;
    int ret = imx586_power_up(&p);
    assert(failure ? ret == -EIO : ret == 0);
    assert(imx586_power_down(&client, &p) == 0);
    assert(!p.enabled && !p.voted && !p.clock_enabled);
    assert(reset.value == 1 && !vana.value && !vana2.value && !clock.enabled);
    for (unsigned i = 0; i < ARRAY_SIZE(supplies); i++) {
        assert(!supplies[i].enabled && !supplies[i].load && !supplies[i].low);
    }
    /* Reuse the same state rather than hiding stale flags with fresh allocation. */
    fail_at = 0;
    assert(imx586_power_up(&p) == 0);
    assert(imx586_power_down(&client, &p) == 0);
    assert(!p.enabled && !p.voted && !p.clock_enabled);
}
int main(void)
{
    check_intervals();
    run_cycle(0);
    /* Six voltage/load/enable groups and the clock enable. */
    for (int i = 1; i <= 19; i++) run_cycle(i);
    puts("IMX586 mode tables, frame timings and 19 injected power-up failures passed");
}
"""
    with tempfile.TemporaryDirectory(prefix="oneplus8-sensor-check-") as name:
        tmp = Path(name)
        (tmp / "check.c").write_text(harness)
        subprocess.run(
            [
                "cc",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-sign-compare",
                "-Wno-unused-parameter",
                str(tmp / "check.c"),
                "-o",
                str(tmp / "check"),
            ],
            check=True,
        )
        subprocess.run([str(tmp / "check")], check=True)


if __name__ == "__main__":
    check(Path(__file__).with_name("imx586.c"))
