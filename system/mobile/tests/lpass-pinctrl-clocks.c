#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", scenario, __LINE__, #x); exit(1); \
} } while (0)
#define dev_err(dev, ...) ((void)(dev))
#define dev_dbg(dev, ...) ((void)(dev))
#define dev_warn(dev, ...) ((void)(dev))
#define __iomem
#define MAX_LPI_NUM_CLKS 2
#define LPI_FLAG_USE_PREDEFINED_PIN_OFFSET 1
#define LPI_FLAG_SLEW_RATE_SAME_REG 2
#define LPI_TLMM_REG_OFFSET 0x1000
#define MAX_NR_GPIO 32
#define GFP_KERNEL 0
#define THIS_MODULE NULL
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define WARN_ON(x) (x)
typedef uint32_t u32;
static const char *scenario;
static int fail_clock = -1, reads;
struct clk { int refs, id; };
struct clk_bulk_data { struct clk *clk; const char *id; };
struct group { unsigned int pin_offset; };
struct lpi_pinctrl_variant_data {
    unsigned int flags, npins;
    struct group *groups;
    void *pins;
};
#define variant lpi_pinctrl_variant_data
struct device {
    void *data;
    bool suspended, disabled;
    int runtime_error, resume_calls, usage;
};
struct platform_device { struct device dev; };
struct pinctrl_desc { void *pctlops, *pmxops, *confops, *owner, *pins;
                      const char *name; unsigned int npins; };
struct gpio_chip { struct device *parent; int base, ngpio; const char *label;
                   bool can_sleep; };
struct lpi_pinctrl {
    struct device *dev;
    struct clk_bulk_data clks[2];
    const struct variant *data;
    char *tlmm_base;
    void *slew_base, *ctrl;
    struct pinctrl_desc desc;
    struct gpio_chip chip;
    bool lock;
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
    CHECK(!dev->disabled);
    if (dev->runtime_error)
        return -22;
    if (dev->suspended) {
        dev->resume_calls++;
        int ret = lpass_lpi_runtime_resume(dev);
        dev->runtime_error = ret;
        if (ret)
            return ret;
        dev->suspended = false;
    }
    dev->usage++;
    return 0;
}
static int pm_runtime_put_autosuspend(struct device *dev)
{
    CHECK(!dev->suspended && dev->usage > 0);
    if (--dev->usage)
        return 0;
    int ret = lpass_lpi_runtime_suspend(dev);
    CHECK(!ret);
    dev->suspended = true;
    return ret;
}

/* Real probe below; hardware and managed publication are modeled here. */
static struct variant probe_data = { .npins = 16 };
static struct gpio_chip lpi_gpio_template;
static int lpi_gpio_pinctrl_ops, lpi_gpio_pinmux_ops, lpi_gpio_pinconf_ops;
static int publication_stage, fail_publication, unpowered_publications;
static void (*managed_action)(void *);
static struct device *managed_device;
static char probe_registers[4];
static void *devm_kzalloc(struct device *dev, size_t size, int flags)
{ (void)dev; (void)flags; return calloc(1, size); }
static void platform_set_drvdata(struct platform_device *p, void *data)
{ p->dev.data = data; }
static void *of_device_get_match_data(struct device *dev)
{ (void)dev; return &probe_data; }
static void *devm_platform_ioremap_resource(struct platform_device *p, int n)
{ (void)p; (void)n; return probe_registers; }
static int dev_err_probe(struct device *d, int ret, const char *message)
{ (void)d; (void)message; return ret; }
static const char *dev_name(struct device *dev) { (void)dev; return "LPASS"; }
static int devm_clk_bulk_get_optional(struct device *d, int n, struct clk_bulk_data *c)
{ (void)d; for (int i = 0; i < n; i++) c[i].clk = &clocks[i]; return 0; }
static void pm_runtime_set_autosuspend_delay(struct device *d, int n)
{ (void)d; (void)n; }
static void pm_runtime_use_autosuspend(struct device *d) { (void)d; }
static void pm_runtime_enable(struct device *d) { d->disabled = false; }
static int pm_runtime_put_sync_suspend(struct device *d)
{ return pm_runtime_put_autosuspend(d); }
static int devm_add_action_or_reset(struct device *d, void (*f)(void *), void *arg)
{ CHECK(d == arg); managed_action = f; managed_device = d; return 0; }
static void mutex_init(bool *lock) { *lock = true; }
static void mutex_destroy(bool *lock) { CHECK(*lock); *lock = false; }
static int publish(void)
{
    publication_stage++;
    if (clocks[0].refs != 1 || clocks[1].refs != 1)
        unpowered_publications++;
    return publication_stage == fail_publication ? -EIO : 0;
}
static void *devm_pinctrl_register(struct device *d, struct pinctrl_desc *desc, void *p)
{ (void)d; (void)desc; int ret = publish(); return ret ? ERR_PTR(ret) : p; }
static int lpi_build_pin_desc_groups(struct lpi_pinctrl *p)
{ (void)p; return publish(); }
static int devm_gpiochip_add_data(struct device *d, struct gpio_chip *c, void *p)
{ (void)d; (void)c; (void)p; return publish(); }
static void release_probe(struct device *d)
{
    CHECK(managed_action && managed_device == d);
    /* Providers are torn down before their earlier managed PM action. */
    publication_stage = 0;
    managed_action(d);
    CHECK(d->disabled && d->suspended && !d->runtime_error && !d->usage);
    for (int i = 0; i < 2; i++) CHECK(clocks[i].refs == 0);
    free(d->data); d->data = NULL; managed_action = NULL;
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
    if (!strncmp(scenario, "probe-", 6)) {
        struct platform_device pdev = { .dev = { .suspended = true, .disabled = true } };
        if (!strcmp(scenario, "probe-pinctrl-error")) fail_publication = 1;
        if (!strcmp(scenario, "probe-groups-error")) fail_publication = 2;
        if (!strcmp(scenario, "probe-gpio-error")) fail_publication = 3;
        int expected = fail_clock >= 0 || fail_publication ? -EIO : 0;
        CHECK(lpi_pinctrl_probe(&pdev) == expected);
        CHECK(!unpowered_publications);
        CHECK(publication_stage == (fail_clock >= 0 ? 0 : fail_publication ? fail_publication : 3));
        release_probe(&pdev.dev);
        /* Retry the same device after the supplier becomes ready. */
        fail_clock = -1; fail_publication = 0;
        CHECK(lpi_pinctrl_probe(&pdev) == 0);
        CHECK(publication_stage == 3 && !unpowered_publications);
        CHECK(pdev.dev.usage == 0);
        release_probe(&pdev.dev);
        printf("PASS: pinctrl/%s\n", scenario);
        return 0;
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
