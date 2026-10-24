/* Count clock ownership using the real PHY callbacks and force-PM helpers. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define GFP_KERNEL 0
#define NUM_PROVIDED_CLKS 2
#define PHY_TYPE_CPHY 1
#define DPM_FLAG_NO_DIRECT_COMPLETE 1
#define GET_CALLBACK(dev, name) ((dev)->name)
#define IS_ERR(p) ((intptr_t)(p) < 0)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define struct_size(p, member, n) (sizeof(*(p)))
typedef unsigned int u32;
struct clk { int prepared, enabled; bool combined; };
struct device {
    void *data, *of_node;
    int (*runtime_suspend)(struct device *), (*runtime_resume)(struct device *);
    struct {
        bool needs_force_resume, smart_suspend, ignore_children, suspended;
        int usage_count, child_count;
    } power;
    int disable_depth, flags;
};
struct platform_device { struct device dev; };
struct msm_dsi_phy;
struct phy_config {
    bool has_phy_lane, has_phy_regulator;
    int num_regulators;
    void *regulator_data;
    struct {
        int (*parse_dt_properties)(struct msm_dsi_phy *), (*pll_init)(struct msm_dsi_phy *);
    } ops;
};
struct clocks { int num; };
struct msm_dsi_phy {
    /* PHY FIELDS */
    bool handoff_provider_registration;
    struct platform_device *pdev;
    struct clocks *provided_clocks;
    const struct phy_config *cfg;
    int id;
    bool regulator_ldo_mode, cphy_mode;
    void *base, *pll_base, *lane_base, *reg_base, *supplies;
    size_t base_size, pll_size, lane_size, reg_size;
};
static struct clk clock_state;
static bool in_runtime, fail_prepare, fail_enable, fail_suspend;
static int prepare_calls, prepare_in_runtime, pm_enables, pm_disables, force_resumes;
static const char *scenario;
static struct msm_dsi_phy *probed;
static void (*clock_release)(void *);
static void *clock_release_data;
static bool managed_pm;
/* Existing command-mode handoff is outside this clock-ownership fixture. */
static bool msm_handoff_preserve;
static bool is_case(const char *s) { return !strcmp(scenario, s); }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static bool clk_is_enabled_when_prepared(struct clk *c) { return c->combined; }
static int clk_prepare(struct clk *c) {
    prepare_calls++;
    if (in_runtime && !c->combined) prepare_in_runtime++;
    if (fail_prepare) return -ENOSPC;
    c->prepared++;
    return 0;
}
static void clk_unprepare(struct clk *c) {
    if (in_runtime && !c->combined) prepare_in_runtime++;
    assert(c->prepared > 0 && c->enabled == 0);
    c->prepared--;
}
static int clk_enable(struct clk *c) {
    assert(c->prepared > 0);
    if (fail_enable) return -EIO;
    c->enabled++;
    return 0;
}
static void clk_disable(struct clk *c) { assert(c->enabled > 0); c->enabled--; }
static int clk_prepare_enable(struct clk *c) {
    int ret = clk_prepare(c);
    if (ret) return ret;
    ret = clk_enable(c);
    if (ret) clk_unprepare(c);
    return ret;
}
static void pm_runtime_disable(struct device *d) { d->disable_depth++; pm_disables++; }
static void pm_runtime_enable(struct device *d) { assert(d->disable_depth > 0); d->disable_depth--; pm_enables++; }
static bool pm_runtime_status_suspended(struct device *d) { return d->power.suspended; }
static void pm_runtime_set_suspended(struct device *d) { d->power.suspended = true; }
static bool dev_pm_smart_suspend(struct device *d) { return d->power.smart_suspend; }
static int atomic_read(int *v) { return *v; }
static void dev_pm_enable_wake_irq_check(struct device *d, bool b) { }
static void dev_pm_disable_wake_irq_check(struct device *d, bool b) { }
static void dev_pm_enable_wake_irq_complete(struct device *d) { }
static void pm_runtime_mark_last_busy(struct device *d) { }
int pm_runtime_force_suspend(struct device *dev);
int pm_runtime_force_resume(struct device *dev);
/* PM CORE */
/* PHY CALLBACKS */
static int suspend_callback(struct device *d) {
    in_runtime = true;
    int ret = fail_suspend ? -EBUSY : dsi_phy_runtime_suspend(d);
    in_runtime = false;
    return ret;
}
static int resume_callback(struct device *d) {
    in_runtime = true;
    int ret = dsi_phy_runtime_resume(d);
    in_runtime = false;
    force_resumes++;
    return ret;
}
static void *devm_kzalloc(struct device *d, size_t n, int f) {
    void *v = calloc(1, n);
    if (!probed) probed = v;
    return v;
}
static int pll_init(struct msm_dsi_phy *p) { return is_case("probe-pll") ? -EIO : 0; }
static const void *of_device_get_match_data(struct device *d) {
    static const struct phy_config cfg = { .ops.pll_init = pll_init };
    return &cfg;
}
static int dsi_phy_get_id(struct msm_dsi_phy *p) { return 0; }
static bool of_property_read_bool(void *n, const char *p) { return false; }
static int of_property_read_u32(void *n, const char *p, u32 *v) { return -ENOENT; }
static void *msm_ioremap_size(struct platform_device *p, const char *s, size_t *n) { return (void *)1; }
static int dev_err_probe(struct device *d, int err, const char *s) { return err; }
static int devm_regulator_bulk_get_const(struct device *d, int n, void *r, void *s) { return 0; }
static void platform_set_drvdata(struct platform_device *p, void *v) { p->dev.data = v; }
static struct clk *msm_clk_get(struct platform_device *p, const char *s) {
    assert(!strcmp(s, "iface"));
    return is_case("probe-get") ? (void *)(intptr_t)-EAGAIN : &clock_state;
}
static int devm_add_action_or_reset(struct device *d, void (*f)(void *), void *v) {
    if (is_case("probe-action")) { f(v); return -ENOMEM; }
    clock_release = f; clock_release_data = v;
    return 0;
}
static void dev_pm_set_driver_flags(struct device *d, int f) { d->flags = f; }
static int devm_pm_runtime_enable(struct device *d) {
    if (is_case("probe-enable")) return -EIO;
    assert(clock_release && (d->flags & DPM_FLAG_NO_DIRECT_COMPLETE));
    managed_pm = true;
    pm_runtime_enable(d);
    return 0;
}
static int of_clk_hw_onecell_get;
static int devm_of_clk_add_hw_provider(struct device *d, int f, void *v) {
    return is_case("probe-provider") ? -EIO : 0;
}
/* PHY PROBE */
static void counts(int prepared, int enabled) {
    assert(clock_state.prepared == prepared && clock_state.enabled == enabled);
    assert(!prepare_in_runtime);
}
/* Model only the surrounding DPM disable-depth ownership. The force helpers
 * and driver callbacks themselves above are extracted from kernel source. */
static int system_suspend(struct device *d) {
    pm_runtime_disable(d);
    int ret = dsi_phy_suspend_late(d);
    if (ret) pm_runtime_enable(d);
    return ret;
}
static int system_resume(struct device *d) {
    int ret = dsi_phy_resume_early(d);
    pm_runtime_enable(d);
    return ret;
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    scenario = argv[1];
    msm_handoff_preserve = false;
    if (!strncmp(scenario, "probe", 5)) {
        struct platform_device p = { .dev.disable_depth = 1 };
        fail_prepare = is_case("probe-prepare");
        int ret = dsi_phy_driver_probe(&p);
        assert(is_case("probe") ? ret == 0 : ret < 0);
        if (is_case("probe")) counts(1, 0);
        if (managed_pm) pm_runtime_disable(&p.dev);
        if (clock_release) clock_release(clock_release_data);
        counts(0, 0);
        assert(p.dev.disable_depth == 1);
        puts("PASS probe/unwind");
        return 0;
    }
    clock_state.combined = !strncmp(scenario, "always-", 7);
    struct platform_device p = { .dev.power.suspended = true };
    struct msm_dsi_phy phy = { .pdev = &p, .ahb_clk = &clock_state };
    struct device *d = &p.dev;
    d->data = &phy;
    d->runtime_suspend = suspend_callback;
    d->runtime_resume = resume_callback;
    assert(dsi_phy_prepare_ahb_clk(&phy) == 0);
    counts(clock_state.combined ? 0 : 1, 0);
    if (is_case("prepare-idempotent")) {
        assert(dsi_phy_prepare_ahb_clk(&phy) == 0);
        counts(1, 0);
    } else if (is_case("always-prepare-error") || is_case("always-enable-error")) {
        fail_prepare = is_case("always-prepare-error");
        fail_enable = is_case("always-enable-error");
        assert(resume_callback(d) < 0);
        counts(0, 0);
        assert(!phy.ahb_clk_prepared && !phy.ahb_clk_enabled);
    } else if (is_case("sleep-idle") || is_case("sleep-abort") || is_case("resume-prepare-error")) {
        assert(system_suspend(d) == 0);
        counts(0, 0);
        assert(d->disable_depth == 2);
        fail_prepare = is_case("resume-prepare-error");
        int ret = system_resume(d);
        assert(ret == (fail_prepare ? -ENOSPC : 0));
        assert(d->disable_depth == 0 && !d->power.needs_force_resume);
        counts(fail_prepare ? 0 : 1, 0);
        /* A later full transition can recover a failed prepare; this does
         * not claim operational PHY recovery between those transitions. */
        if (fail_prepare) {
            fail_prepare = false;
            assert(system_suspend(d) == 0 && system_resume(d) == 0);
            counts(1, 0);
        }
    } else if (!is_case("cleanup-idle")) {
        assert(resume_callback(d) == 0);
        d->power.suspended = false;
        d->power.usage_count = is_case("sleep-unused") ? 1 : 2;
        counts(1, 1);
        if (is_case("runtime") || is_case("always-runtime")) {
            assert(suspend_callback(d) == 0);
            counts(clock_state.combined ? 0 : 1, 0);
            assert(resume_callback(d) == 0);
            counts(1, 1);
        } else if (is_case("suspend-error")) {
            fail_suspend = true;
            assert(system_suspend(d) == -EBUSY);
            assert(d->disable_depth == 0);
            counts(1, 1);
        } else if (strncmp(scenario, "cleanup-", 8) && !is_case("always-cleanup")) {
            assert(system_suspend(d) == 0);
            counts(0, 0);
            assert(d->disable_depth == 2);
            fail_enable = is_case("resume-enable-error");
            fail_prepare = is_case("resume-active-prepare-error");
            int ret = system_resume(d);
            assert(ret == (fail_prepare ? -ENOSPC : fail_enable ? -EIO : 0));
            assert(d->disable_depth == 0 && !d->power.needs_force_resume);
            counts(fail_prepare || (clock_state.combined && fail_enable) ? 0 : 1,
                   is_case("sleep-unused") || fail_enable || fail_prepare ? 0 : 1);
            if (fail_prepare) {
                fail_prepare = false;
                assert(system_suspend(d) == 0 && system_resume(d) == 0);
                counts(1, 0);
                assert(resume_callback(d) == 0);
                counts(1, 1);
            }
            if (is_case("sleep-unused") || fail_enable) {
                fail_enable = false;
                assert(resume_callback(d) == 0);
                counts(1, 1);
            }
        }
    }
    dsi_phy_release_ahb_clk(&phy);
    counts(0, 0);
    assert(!phy.ahb_clk_prepared && !phy.ahb_clk_enabled);
    assert(d->disable_depth == 0 && pm_enables == pm_disables);
    printf("PASS prepare_calls=%d force_resume_callbacks=%d\n", prepare_calls, force_resumes);
    return 0;
}
