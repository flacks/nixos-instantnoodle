"""Check stock mode geometry and fault cleanup in the real sensor power code."""

from pathlib import Path
import re
import subprocess
import tempfile


def check(path):
    source = path.read_text()
    mode = source.split("mode_4000x3000_regs[] = {", 1)[1].split("};", 1)[0]
    regs = {
        int(a, 16): int(b, 16)
        for a, b in re.findall(r"\{ (0x[0-9a-f]+), (0x[0-9a-f]+) \}", mode)
    }

    def word(address):
        return regs[address] * 256 + regs[address + 1]

    assert word(0x034C) == 4000 and word(0x034E) == 3000
    assert word(0x0342) == 7872 and word(0x0340) == 3695
    assert regs[0x0112] == regs[0x0113] == 10
    assert regs[0x0900] == 1 and regs[0x0901] == 0x22
    assert regs[0x0114] == 2  # Three trios.
    power = source.split("enum imx586_supply", 1)[1]
    power = "enum imx586_supply" + power.split("/**\n * struct imx586 -", 1)[0]
    harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#define BIT(n) (1UL << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define dev_err(...) ((void)0)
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
    harness += (
        power
        + r"""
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
    run_cycle(0);
    /* Six voltage/load/enable groups and the clock enable. */
    for (int i = 1; i <= 19; i++) run_cycle(i);
    puts("IMX586 stock geometry and 19 injected power-up failures passed");
}
"""
    )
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
