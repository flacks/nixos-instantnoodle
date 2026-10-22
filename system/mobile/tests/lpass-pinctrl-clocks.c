#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", scenario, __LINE__, #x); exit(1); \
} } while (0)
#define dev_err(dev, ...) ((void)(dev))
#define dev_dbg(dev, ...) ((void)(dev))
#define __iomem
#define MAX_LPI_NUM_CLKS 2
#define LPI_FLAG_USE_PREDEFINED_PIN_OFFSET 1
#define LPI_TLMM_REG_OFFSET 0x1000
typedef uint32_t u32;
static const char *scenario;
static int fail_clock = -1, reads;
struct clk { int refs, id; };
struct clk_bulk_data { struct clk *clk; };
struct group { unsigned int pin_offset; };
struct variant { unsigned int flags; struct group *groups; };
struct device {
    void *data;
    bool suspended, disabled;
    int runtime_error, resume_calls;
};
struct lpi_pinctrl {
    struct device *dev;
    struct clk_bulk_data clks[2];
    struct variant *data;
    char *tlmm_base;
};
static struct clk clocks[2];
enum { PCE_STATUS_ACQUIRED, PCE_STATUS_PREPARED, PCE_STATUS_ENABLED };
struct pm_clock_entry { struct clk *clk; int status; };
struct pm_subsys_data { struct pm_clock_entry entries[2]; };
static struct pm_subsys_data psd;
#define list_for_each_entry(ce, ignored, field) \
    for (ce = psd->entries; ce < psd->entries + 2; ce++)
static struct pm_subsys_data *dev_to_psd(struct device *dev) { (void)dev; return &psd; }
static int pm_clk_op_lock(struct pm_subsys_data *p, unsigned long *flags, const char *name)
{ (void)p; (void)flags; (void)name; return 0; }
static void pm_clk_op_unlock(struct pm_subsys_data *p, unsigned long *flags)
{ (void)p; (void)flags; }
static void *dev_get_drvdata(struct device *dev) { return dev->data; }
static void pm_runtime_disable(struct device *dev) { dev->disabled = true; }
static void pm_runtime_dont_use_autosuspend(struct device *dev) { (void)dev; }
static bool pm_runtime_status_suspended(struct device *dev) { return dev->suspended; }
static void pm_runtime_set_suspended(struct device *dev)
{
    CHECK(dev->disabled || dev->runtime_error);
    dev->suspended = true;
    dev->runtime_error = 0;
}
static int clk_prepare_enable(struct clk *c)
{
    if (c->id == fail_clock)
        return -5;
    c->refs++;
    return 0;
}
static int clk_enable(struct clk *c) { return clk_prepare_enable(c); }
static void clk_disable_unprepare(struct clk *c) { CHECK(c->refs > 0); c->refs--; }
static int clk_bulk_prepare_enable(int n, struct clk_bulk_data *clks)
{
    for (int i = 0; i < n; i++) {
        int ret = clk_prepare_enable(clks[i].clk);
        if (ret) {
            while (i--)
                clk_disable_unprepare(clks[i].clk);
            return ret;
        }
    }
    return 0;
}
static void clk_bulk_disable_unprepare(int n, struct clk_bulk_data *clks)
{ while (n--) clk_disable_unprepare(clks[n].clk); }
static u32 ioread32(void *p)
{
    (void)p;
    for (int i = 0; i < 2; i++) CHECK(clocks[i].refs == 1);
    reads++;
    return 42;
}
static int lpass_lpi_runtime_resume(struct device *dev);
static int lpass_lpi_runtime_suspend(struct device *dev);
/* runtime.c's persistent-error contract; actual hardware callbacks below. */
static int pm_runtime_resume_and_get(struct device *dev)
{
    CHECK(!dev->disabled && dev->suspended);
    if (dev->runtime_error)
        return -22;
    dev->resume_calls++;
    int ret = lpass_lpi_runtime_resume(dev);
    dev->runtime_error = ret;
    if (!ret)
        dev->suspended = false;
    return ret;
}
static int pm_runtime_put_autosuspend(struct device *dev)
{
    CHECK(!dev->suspended);
    int ret = lpass_lpi_runtime_suspend(dev);
    CHECK(!ret);
    dev->suspended = true;
    return ret;
}

/* DRIVER FUNCTIONS */

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    scenario = argv[1];
    if (strstr(scenario, "core-error")) fail_clock = 0;
    if (strstr(scenario, "audio-error")) fail_clock = 1;
    struct variant data = {0};
    char registers[4];
    struct device dev = { .suspended = true };
    struct lpi_pinctrl p = { .dev = &dev, .data = &data, .tlmm_base = registers };
    dev.data = &p;
    for (int i = 0; i < 2; i++) {
        clocks[i].id = i;
        p.clks[i].clk = &clocks[i];
        psd.entries[i] = (struct pm_clock_entry){ .clk = &clocks[i], .status = PCE_STATUS_ACQUIRED };
    }
    u32 value = 0;
    if (!strcmp(scenario, "cleanup-active")) {
        CHECK(pm_runtime_resume_and_get(&dev) == 0);
        lpass_lpi_pm_disable(&dev);
        CHECK(dev.disabled && dev.suspended && !dev.runtime_error);
        for (int i = 0; i < 2; i++) CHECK(clocks[i].refs == 0);
        return 0;
    }
    int ret = lpi_gpio_read(&p, 0, 0, &value);
    CHECK(ret == (fail_clock < 0 ? 0 : -5));
    CHECK(reads == (fail_clock < 0 ? 1 : 0));
    CHECK(value == (fail_clock < 0 ? 42U : 0U));
    for (int i = 0; i < 2; i++) CHECK(clocks[i].refs == 0);
    if (!strcmp(scenario, "cleanup-idle")) {
        lpass_lpi_pm_disable(&dev);
        CHECK(dev.disabled && dev.suspended && !dev.runtime_error);
        for (int i = 0; i < 2; i++) CHECK(clocks[i].refs == 0);
    }
    if (!strncmp(scenario, "reprobe-", 8)) {
        fail_clock = -1;
        CHECK(lpi_gpio_read(&p, 0, 0, &value) == -22);
        CHECK(!reads && dev.resume_calls == 1);
        lpass_lpi_pm_disable(&dev);
        CHECK(dev.disabled && dev.suspended);
        for (int i = 0; i < 2; i++) CHECK(clocks[i].refs == 0);
        /* pm_runtime_reinit() does not reset an already-suspended device. */
        dev.disabled = false;
        CHECK(lpi_gpio_read(&p, 0, 0, &value) == 0);
        CHECK(reads == 1 && dev.resume_calls == 2 && !dev.runtime_error);
        CHECK(value == 42U);
        for (int i = 0; i < 2; i++) CHECK(clocks[i].refs == 0);
    }
    printf("PASS: pinctrl/%s\n", scenario);
    return 0;
}
