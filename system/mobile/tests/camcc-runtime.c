/* Count runtime-PM ownership at real common.c boundary calls. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define GFP_KERNEL 0
#define pr_err(...) do { if (0) fprintf(stderr, __VA_ARGS__); } while (0)
#define IS_ERR(p) ((intptr_t)(p) < 0)
#define PTR_ERR(p) ((int)(intptr_t)(p))
typedef uint32_t u32;
struct device { void *of_node; struct { void *owner; } *driver; };
struct platform_device { struct device dev; };
struct regmap { int unused; };
struct clk_init_data { const char *name; };
struct clk_hw { const struct clk_init_data *init; };
struct clk_regmap { struct clk_hw hw; };
struct clk_alpha_pll { const void *config, *regs; struct clk_regmap clkr; };
struct qcom_cc_driver_data {
    struct clk_alpha_pll **alpha_plls; size_t num_alpha_plls;
    const u32 *clk_cbcrs; size_t num_clk_cbcrs;
    void *dfs_rcgs; size_t num_dfs_rcgs;
    void (*clk_regs_configure)(struct device *, struct regmap *);
};
struct qcom_cc_desc {
    void *config; struct clk_regmap **clks; size_t num_clks;
    void *resets; size_t num_resets; void *gdscs; size_t num_gdscs;
    bool use_rpm; const struct qcom_cc_driver_data *driver_data;
    struct clk_hw **clk_hws; size_t num_clk_hws;
};
struct reset_controller { void *of_node, *ops, *owner; size_t nr_resets; };
struct qcom_reset_controller { struct reset_controller rcdev; struct regmap *regmap; void *reset_map; };
struct qcom_cc { struct qcom_reset_controller reset; void *pd_list; struct clk_regmap **rclks; size_t num_rclks; };
struct gdsc_desc { struct device *dev; void *scs; size_t num; void *pd_list; };
static int cam_cc_sm8250_regmap_config, cam_cc_sm8250_resets[6], cam_cc_sm8250_gdscs[7];
static struct clk_regmap dummy_clock;
static struct clk_regmap *cam_cc_sm8250_clocks[] = { &dummy_clock };
static int qcom_reset_ops, qcom_cc_gdsc_unregister, qcom_cc_clk_hw_get;
static const char *failure;
static bool pm_enabled;
static int pm_gets, pm_puts, refs, unprotected, pll_writes, branch_writes, branch_bad, allocs;
static int fail(const char *s) { return strcmp(s, failure) == 0 ? -EIO : 0; }
static void access_mmio(void) { if (refs <= 0) unprotected++; }
static void *devm_kzalloc(struct device *d, size_t s, int f) {
    allocs++;
    if ((allocs == 1 && fail("alloc")) || (allocs == 2 && fail("gdsc-alloc"))) return NULL;
    return calloc(1, s);
}
static int devm_pm_domain_attach_list(struct device *d, void *a, void *b) { return fail("attach"); }
static int devm_pm_runtime_enable(struct device *d) { if (fail("enable")) return -EIO; pm_enabled = true; return 0; }
static int pm_runtime_resume_and_get(struct device *d) {
    if (fail("resume")) return -EIO;
    pm_gets++; refs++; return 0;
}
static void pm_runtime_put(struct device *d) { pm_puts++; refs--; }
static void qcom_clk_alpha_pll_configure(struct clk_alpha_pll *p, struct regmap *r) { access_mmio(); pll_writes++; }
static void clk_lucid_pll_configure(struct clk_alpha_pll *p, struct regmap *r, void *c) { access_mmio(); pll_writes++; }
static void clk_zonda_pll_configure(struct clk_alpha_pll *p, struct regmap *r, void *c) { access_mmio(); pll_writes++; }
static void qcom_branch_set_clk_en(struct regmap *r, u32 reg) { access_mmio(); branch_writes++; if (reg != 0xc16c) branch_bad++; }
static int devm_reset_controller_register(struct device *d, struct reset_controller *r) { access_mmio(); return fail("reset"); }
static int gdsc_register(struct gdsc_desc *s, struct reset_controller *r, struct regmap *m) { access_mmio(); return fail("gdsc"); }
static int devm_add_action_or_reset(struct device *d, int a, void *v) { return fail("action"); }
static int qcom_cc_register_rcg_dfs(struct regmap *r, void *v, size_t n) { access_mmio(); return 0; }
static void qcom_cc_drop_protected(struct device *d, struct qcom_cc *c) { }
static int devm_clk_hw_register(struct device *d, struct clk_hw *c) { access_mmio(); return fail("clock"); }
/* CRITICAL COUNT */
static int devm_clk_register_regmap(struct device *d, struct clk_regmap *c) {
    access_mmio(); if (fail("clock")) return -EIO;
    /* A critical CCF clock retains its runtime reference after prepare. */
    if (pm_enabled) refs += CRITICAL_COUNT;
    return 0;
}
static int devm_of_clk_add_hw_provider(struct device *d, int cb, void *v) { access_mmio(); return fail("provider"); }
static int qcom_cc_icc_register(struct device *d, const struct qcom_cc_desc *c) { return fail("icc"); }
static struct regmap *qcom_cc_map(struct platform_device *p, const struct qcom_cc_desc *c) {
    static struct regmap map; return fail("map") ? (void *)(intptr_t)-EIO : &map;
}
/* DRIVER DATA */
/* COMMON AND PROBE */
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    failure = argv[1];
    typeof(((struct device *)0)->driver[0]) driver = { 0 };
    struct platform_device p = { .dev.driver = &driver };
    int ret = cam_cc_sm8250_probe(&p);
    bool success = strcmp(failure, "success") == 0;
    bool early = !strcmp(failure, "map") || !strcmp(failure, "alloc") ||
                 !strcmp(failure, "attach") || !strcmp(failure, "enable") || !strcmp(failure, "resume");
    bool ok = (success ? ret == 0 : ret < 0) && refs == 0 && pm_gets == pm_puts &&
              pm_gets == (early ? 0 : 1) && !unprotected && !branch_bad &&
              pll_writes == (early ? 0 : 5) && branch_writes == (early ? 0 : 1);
    printf("%s ret=%d refs=%d get/put=%d/%d unprotected=%d pll=%d branch=%d\n",
           ok ? "PASS" : "FAIL", ret, refs, pm_gets, pm_puts, unprotected, pll_writes, branch_writes);
    return !ok;
}
