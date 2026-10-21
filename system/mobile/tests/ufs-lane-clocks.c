#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", scenario, __LINE__, #x); exit(1); \
} } while (0)
#define IS_ERR(p) ((intptr_t)(p) < 0)
#define PTR_ERR(p) ((int)(intptr_t)(p))

static const char *scenario;
struct clk { int refs, calls; };
struct clk_bulk_data { struct clk *clk; };
struct device { bool acpi; };
struct ufs_hba { struct device *dev; unsigned int lanes_per_direction; };
/* Both representations let the same test exercise the pre-fix source. */
struct ufs_qcom_host {
    struct ufs_hba *hba;
    struct clk_bulk_data *clks;
    unsigned int num_clks;
    struct clk *tx_lane0_sync_clk, *rx_lane0_sync_clk, *rx_lane1_sync_clk;
    bool is_lane_clks_enabled;
};

static struct clk clocks[4]; /* lane clocks 0..2; core clock 3 */
static struct clk_bulk_data all[4];
static int fail_enable = -1, fail_lookup = -1;
static unsigned int lookup_mask;

static int clk_prepare_enable(struct clk *clk)
{
    if (!clk)
        return 0;
    CHECK(!IS_ERR(clk));
    clk->calls++;
    if (clk - clocks == fail_enable)
        return -5;
    clk->refs++;
    return 0;
}

static void clk_disable_unprepare(struct clk *clk)
{
    if (!clk)
        return;
    CHECK(!IS_ERR(clk));
    CHECK(clk->refs > 0);
    clk->refs--;
}

static int clk_bulk_prepare_enable(int n, struct clk_bulk_data *bulk)
{
    for (int i = 0; i < n; ++i) {
        int ret = clk_prepare_enable(bulk[i].clk);
        if (ret) {
            while (i--)
                clk_disable_unprepare(bulk[i].clk);
            return ret;
        }
    }
    return 0;
}

static void clk_bulk_disable_unprepare(int n, struct clk_bulk_data *bulk)
{
    while (n--)
        clk_disable_unprepare(bulk[n].clk);
}

static struct clk *devm_clk_get(struct device *dev, const char *name)
{
    (void)dev;
    const char *names[] = {"tx_lane0_sync_clk", "rx_lane0_sync_clk", "rx_lane1_sync_clk"};
    for (int i = 0; i < 3; ++i) {
        if (!strcmp(names[i], name)) {
            lookup_mask |= 1U << i;
            return i == fail_lookup ? (struct clk *)(intptr_t)-517 : &clocks[i];
        }
    }
    CHECK(false);
    return NULL;
}

static int devm_clk_bulk_get_all(struct device *dev, struct clk_bulk_data **bulk)
{
    (void)dev;
    lookup_mask = 15;
    *bulk = all;
    return 4;
}

static bool has_acpi_companion(struct device *dev) { return dev->acpi; }
static int dev_err_probe(struct device *dev, int err, const char *message)
{
    (void)dev; (void)message;
    return err;
}

/* DRIVER FUNCTIONS */

static void empty(void)
{
    for (unsigned int i = 0; i < 4; ++i)
        CHECK(clocks[i].refs == 0);
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    scenario = argv[1];
    for (int i = 0; i < 4; ++i)
        all[i].clk = &clocks[i];
    struct device dev = { .acpi = !strcmp(scenario, "acpi") };
    struct ufs_hba hba = { .dev = &dev, .lanes_per_direction = 2 };
    struct ufs_qcom_host host = { .hba = &hba };

    if (!strcmp(scenario, "lookup-errors")) {
        for (int stage = 0; stage < 3; ++stage) {
            host = (struct ufs_qcom_host){ .hba = &hba };
            fail_lookup = stage;
            CHECK(ufs_qcom_init_lane_clks(&host) == -517);
            CHECK(!host.is_lane_clks_enabled);
            empty();
        }
        return 0;
    }
    if (!strcmp(scenario, "single-lane")) {
        hba.lanes_per_direction = 1;
        fail_lookup = 2;
    }
    CHECK(ufs_qcom_init_lane_clks(&host) == 0);
    if (!strcmp(scenario, "ownership")) {
        CHECK(lookup_mask == 7);
        clocks[3].refs = 1; /* independently held by the UFS core */
        CHECK(ufs_qcom_enable_lane_clks(&host) == 0);
        CHECK(clocks[3].refs == 1 && clocks[3].calls == 0);
        ufs_qcom_disable_lane_clks(&host);
        CHECK(clocks[3].refs == 1);
        clocks[3].refs = 0;
    } else if (!strcmp(scenario, "enable-errors")) {
        for (int stage = 0; stage < 3; ++stage) {
            fail_enable = stage;
            CHECK(ufs_qcom_enable_lane_clks(&host) == -5);
            CHECK(!host.is_lane_clks_enabled);
            empty();
            fail_enable = -1;
            CHECK(ufs_qcom_enable_lane_clks(&host) == 0);
            ufs_qcom_disable_lane_clks(&host);
            empty();
        }
    } else {
        for (int cycle = 0; cycle < 100; ++cycle) {
            CHECK(ufs_qcom_enable_lane_clks(&host) == 0);
            CHECK(ufs_qcom_enable_lane_clks(&host) == 0);
            ufs_qcom_disable_lane_clks(&host);
            ufs_qcom_disable_lane_clks(&host);
            CHECK(!host.is_lane_clks_enabled);
            empty();
        }
        if (hba.lanes_per_direction == 1) {
            CHECK(lookup_mask == 3);
            CHECK(clocks[2].calls == 0);
        }
        if (dev.acpi)
            CHECK(lookup_mask == 0);
    }
    empty();
    printf("PASS: %s\n", scenario);
    return 0;
}
