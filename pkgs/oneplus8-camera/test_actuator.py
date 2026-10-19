"""Exercise the actual actuator power/control functions with injected I/O faults."""

import subprocess
import tempfile
from pathlib import Path


def function(source, name):
    start = source.index("static int " + name + "(")
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def check():
    source = Path(__file__).with_name("lc898217xc.c").read_text()
    source = source.replace("static int __maybe_unused ", "static int ")
    definitions = source[source.index("#define LC898217XC_NAME") :]
    definitions = definitions.split("struct lc898217xc {", 1)[0]
    selected = "\n".join(
        function(source, name)
        for name in (
            "lc898217xc_set_dac",
            "lc898217xc_power_on",
            "lc898217xc_power_off",
            "lc898217xc_runtime_suspend",
            "lc898217xc_runtime_resume",
            "lc898217xc_set_ctrl",
        )
    )
    harness = r"""
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define CCI_REG16(r) ((r) | 0x10000)
#define CCI_REG8(r) (r)
#define dev_err(...) ((void)0)
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define V4L2_CID_FOCUS_ABSOLUTE 17
#define false 0
typedef uint64_t u64;
typedef uint16_t u16;
struct device { void *data; };
struct i2c_client { struct device dev; };
struct regulator_bulk_data { int unused; };
struct v4l2_ctrl_handler { int error; };
struct v4l2_ctrl { struct v4l2_ctrl_handler *handler; int id, val; };
struct v4l2_ctrl_ops { int (*s_ctrl)(struct v4l2_ctrl *); };
struct v4l2_subdev { struct device *dev; struct v4l2_ctrl_handler *ctrl_handler; };
struct regmap { int unused; };
struct lc898217xc {
    struct regulator_bulk_data supplies[2];
    struct v4l2_ctrl_handler ctrls;
    struct v4l2_ctrl *focus;
    struct v4l2_subdev sd;
    struct regmap *regmap;
};
static int enabled, enable_error, init_error, read_error, dac_error;
static int disable_error, busy_reads, reads, writes, dac, pm_users;
static int initialized_position = 512;
static struct v4l2_ctrl initialized_control;
static void v4l2_ctrl_handler_init(struct v4l2_ctrl_handler *h, int count)
{ assert(count == 1); h->error = 0; }
static struct v4l2_ctrl *v4l2_ctrl_new_std(struct v4l2_ctrl_handler *h,
    const struct v4l2_ctrl_ops *ops, int id, int min, int max, int step, int value)
{
    assert(min == 0 && max == 2047 && step == 1);
    initialized_control = (struct v4l2_ctrl){.handler = h, .id = id, .val = value};
    return &initialized_control;
}
static struct lc898217xc *sd_to_lc898217xc(struct v4l2_subdev *s)
{ return container_of(s, struct lc898217xc, sd); }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static struct i2c_client *to_i2c_client(struct device *d)
{ return container_of(d, struct i2c_client, dev); }
static int regulator_bulk_enable(unsigned n, struct regulator_bulk_data *s)
{
    assert(n == 2);
    if (enable_error) return enable_error;
    assert(!enabled); enabled = 1; return 0;
}
static int regulator_bulk_disable(unsigned n, struct regulator_bulk_data *s)
{
    assert(n == 2 && enabled);
    if (disable_error) return disable_error;
    enabled = 0; return 0;
}
static void usleep_range(int low, int high) { assert(low <= high); }
static int cci_write(struct regmap *m, unsigned reg, u64 val, int *error)
{
    assert(enabled); writes++;
    if (reg == 0xe0) { assert(val == 1); return init_error; }
    assert(reg == (0x84 | 0x10000));
    if (dac_error) return dac_error;
    dac = val; return 0;
}
static int cci_read(struct regmap *m, unsigned reg, u64 *val, int *error)
{
    assert(enabled); reads++;
    if (read_error) return read_error;
    if (reg == (0x84 | 0x10000)) { *val = initialized_position; return 0; }
    assert(reg == 0xb3);
    *val = reads <= busy_reads; return 0;
}
#define read_poll_timeout(op, value, cond, delay, timeout, before, ...) \
({ int result = -ETIMEDOUT; \
   for (int i = 0; i <= (timeout) / (delay); i++) { \
       value = op(__VA_ARGS__); if (cond) { result = 0; break; } \
   } result; })
static int pm_runtime_get_if_in_use(struct device *d)
{ if (!pm_users) return 0; pm_users++; return 1; }
static void pm_runtime_put(struct device *d) { assert(pm_users > 1); pm_users--; }
"""
    harness += (
        definitions
        + selected
        + "\nstatic const struct v4l2_ctrl_ops lc898217xc_ctrl_ops = {0};\n"
        + function(source, "lc898217xc_init_controls")
        + r"""
int main(void)
{
    struct i2c_client client = {0};
    struct lc898217xc lens = {.sd.dev = &client.dev};
    struct v4l2_ctrl ctrl = {
        .handler = &lens.ctrls, .id = V4L2_CID_FOCUS_ABSOLUTE, .val = 512,
    };
    client.dev.data = &lens.sd; lens.focus = &ctrl;

    enable_error = -EIO;
    assert(lc898217xc_power_on(&lens) == -EIO && !enabled && !writes);
    enable_error = 0; init_error = -EREMOTEIO;
    assert(lc898217xc_power_on(&lens) == -EREMOTEIO && !enabled && !reads);
    init_error = 0; read_error = -ENXIO;
    assert(lc898217xc_power_on(&lens) == -ENXIO && !enabled);
    read_error = 0; reads = 0; busy_reads = 1000;
    assert(lc898217xc_power_on(&lens) == -ETIMEDOUT && !enabled);
    assert(reads == 401);
    reads = 0; busy_reads = 3;
    assert(lc898217xc_power_on(&lens) == 0 && enabled && reads == 4);
    read_error = -EIO;
    assert(lc898217xc_init_controls(&lens) == -EIO);
    read_error = 0; initialized_position = 2048;
    assert(lc898217xc_init_controls(&lens) == -ERANGE);
    initialized_position = 512;
    assert(lc898217xc_init_controls(&lens) == 0);
    assert(lens.focus->val == 512 && lens.sd.ctrl_handler == &lens.ctrls);
    lens.focus = &ctrl;
    assert(lc898217xc_power_off(&lens) == 0 && !enabled);

    /* The OnePlus 8 actuator remains busy for about 87 ms after initialization. */
    reads = 0; busy_reads = 90;
    assert(lc898217xc_power_on(&lens) == 0 && enabled && reads == 91);
    assert(lc898217xc_power_off(&lens) == 0 && !enabled);
    busy_reads = 0;

    dac_error = -EIO;
    assert(lc898217xc_runtime_resume(&client.dev) == -EIO && !enabled);
    dac_error = 0;
    assert(lc898217xc_runtime_resume(&client.dev) == 0 && dac == 512);
    pm_users = 1; ctrl.val = 600;
    assert(lc898217xc_set_ctrl(&ctrl) == 0 && dac == 600 && pm_users == 1);
    dac_error = -EIO;
    assert(lc898217xc_set_ctrl(&ctrl) == -EIO && pm_users == 1);
    dac_error = 0; disable_error = -EIO;
    assert(lc898217xc_runtime_suspend(&client.dev) == -EIO && enabled);
    disable_error = 0;
    assert(lc898217xc_runtime_suspend(&client.dev) == 0 && !enabled);
    pm_users = 0; ctrl.val = 700;
    int old_writes = writes;
    assert(lc898217xc_set_ctrl(&ctrl) == 0 && writes == old_writes);
    ctrl.id = -1;
    assert(lc898217xc_set_ctrl(&ctrl) == -EINVAL && writes == old_writes);
    assert(lc898217xc_runtime_resume(&client.dev) == 0 && dac == 700);
    assert(lc898217xc_runtime_suspend(&client.dev) == 0 && !enabled);
    puts("Actuator power, timeout, resume and inactive-control checks passed");
}
"""
    )
    with tempfile.TemporaryDirectory(prefix="oneplus8-actuator-test-") as name:
        root = Path(name)
        (root / "test.c").write_text(harness)
        subprocess.run(
            [
                "cc",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-parameter",
                "-Wno-unused-variable",
                str(root / "test.c"),
                "-o",
                str(root / "test"),
            ],
            check=True,
        )
        subprocess.run([str(root / "test")], check=True)


if __name__ == "__main__":
    check()
