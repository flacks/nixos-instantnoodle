#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s/%s:%d: %s\n", kind, scenario, __LINE__, #x); exit(1); \
} } while (0)
#define dev_err(...) ((void)0)

static const char *kind, *scenario;
struct clk { int refs, owner_refs, id; };
struct regmap { bool cache_only, dirty; };
struct device {
    void *data;
    bool suspended, disabled;
    int runtime_error, resume_calls;
};
struct platform_device { struct device dev; };
struct lpass_macro_pds { struct device *dev; bool released; };
struct macro {
    struct device *dev;
    struct regmap *regmap;
    struct clk *macro, *dcodec, *mclk, *npl, *fsgen;
    bool has_npl_clk;
    struct lpass_macro_pds *pds;
};
static struct clk clocks[5];
static struct regmap cache;
static int fail_clock = -1, fail_sync;
static int clock_count;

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
static void regcache_cache_only(struct regmap *r, bool value) { r->cache_only = value; }
static void regcache_mark_dirty(struct regmap *r) { r->dirty = true; }

static int clk_prepare_enable(struct clk *c)
{
    if (!c)
        return 0;
    if (c->id == fail_clock)
        return -5;
    c->refs++;
    return 0;
}

static void clk_disable_unprepare(struct clk *c)
{
    if (!c)
        return;
    CHECK(cache.cache_only);
    CHECK(c->refs > c->owner_refs);
    c->refs--;
}

static int regcache_sync(struct regmap *r)
{
    CHECK(!r->cache_only);
    for (int i = 0; i < clock_count; i++)
        CHECK(clocks[i].refs > clocks[i].owner_refs);
    if (fail_sync)
        return -74;
    r->dirty = false;
    return 0;
}

/* Only the power-domain and PM devres actions are modeled here. */
static struct { void (*action)(void *); void *data; } actions[4];
static unsigned int action_count;

static int devm_add_action_or_reset(struct device *dev,
                                    void (*action)(void *), void *data)
{
    (void)dev;
    CHECK(action_count < 4);
    actions[action_count].action = action;
    actions[action_count++].data = data;
    return 0;
}

static void release_actions(void)
{
    while (action_count) {
        action_count--;
        actions[action_count].action(actions[action_count].data);
    }
}

static void lpass_macro_pds_exit(struct lpass_macro_pds *pds)
{
    if (!pds)
        return;
    CHECK(!pds->released);
    for (int i = 0; i < clock_count; i++)
        CHECK(clocks[i].refs == clocks[i].owner_refs);
    CHECK(pds->dev->disabled); /* no future PM callback after domain detach */
    pds->released = true;
}

/* DRIVER FUNCTIONS */

/* Model runtime.c's persistent-error contract around the real driver callback.
 * A failed resume leaves RPM_SUSPENDED and latches non-transient errors. Later
 * attempts return -EINVAL without invoking the driver. Disabling/re-enabling
 * PM does not clear that error; __pm_runtime_set_status() does.
 */
static int runtime_resume(struct device *dev)
{
    CHECK(!dev->disabled && dev->suspended);
    if (dev->runtime_error)
        return -22;
    dev->resume_calls++;
    int ret = macro_runtime_resume(dev);
    dev->runtime_error = ret;
    if (!ret)
        dev->suspended = false;
    return ret;
}

static void expect_idle(void)
{
    CHECK(cache.cache_only && cache.dirty);
    for (int i = 0; i < clock_count; i++)
        CHECK(clocks[i].refs == clocks[i].owner_refs);
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    kind = argv[1];
    scenario = argv[2];
    clock_count = !strcmp(kind, "va") ? 4 : 5;
    struct platform_device pdev = {0};
    struct device *dev = &pdev.dev;
    struct lpass_macro_pds pds = { .dev = dev };
    struct macro macro = {
        .dev = dev, .regmap = &cache, .macro = &clocks[0],
        .dcodec = &clocks[1], .mclk = &clocks[2], .npl = &clocks[3],
        .fsgen = &clocks[4], .has_npl_clk = true, .pds = &pds,
    };
    dev->data = &macro;
    for (int i = 0; i < clock_count; i++) {
        clocks[i].id = i;
        clocks[i].owner_refs = !strcmp(scenario, "shared");
        clocks[i].refs = clocks[i].owner_refs + 1; /* active after probe */
    }
    if (!strncmp(scenario, "devres-", 7) || !strcmp(scenario, "probe-error")) {
        register_cleanup(dev);
        if (strcmp(scenario, "devres-active")) {
            CHECK(macro_runtime_suspend(dev) == 0);
            dev->suspended = true;
        }
        if (!strcmp(scenario, "probe-error"))
            CHECK(probe_error(dev) == -5);
        else
            remove_driver(&pdev);
        release_actions();
        CHECK(pds.released && dev->disabled);
        expect_idle();
        return 0;
    }
    if (!strcmp(scenario, "remove-active")) {
        macro_pm_disable(dev);
        CHECK(dev->disabled);
        expect_idle();
        return 0;
    }
    CHECK(macro_runtime_suspend(dev) == 0);
    expect_idle();
    dev->suspended = true;
    if (!strcmp(scenario, "remove-idle")) {
        macro_pm_disable(dev);
        CHECK(dev->disabled);
        expect_idle();
        return 0;
    }

    if (!strncmp(scenario, "reprobe-", 8)) {
        bool clock_error = !strcmp(scenario, "reprobe-clock");
        fail_clock = clock_error ? 0 : -1;
        fail_sync = !clock_error;
        CHECK(runtime_resume(dev) == (clock_error ? -5 : -74));
        expect_idle();
        CHECK(dev->suspended && dev->resume_calls == 1);
        fail_clock = -1;
        fail_sync = 0;
        /* A retry on the same failed binding must remain blocked. */
        CHECK(runtime_resume(dev) == -22);
        CHECK(dev->resume_calls == 1);
        if (!strcmp(kind, "rx")) {
            macro_pm_disable(dev);
        } else {
            register_cleanup(dev);
            CHECK(probe_error(dev) == -5);
            release_actions();
            CHECK(pds.released);
        }
        CHECK(dev->disabled);
        expect_idle(); /* Failed resume must not be unprepared twice. */
        /* driver-core pm_runtime_reinit() only resets an ACTIVE device;
         * this failed resume is already SUSPENDED. Re-enable for a new probe.
         */
        dev->disabled = false;
        CHECK(runtime_resume(dev) == 0);
        CHECK(dev->resume_calls == 2 && !dev->runtime_error);
        CHECK(macro_runtime_suspend(dev) == 0);
        expect_idle();
        printf("PASS: %s/%s\n", kind, scenario);
        return 0;
    }

    if (!strcmp(scenario, "clock-errors")) {
        for (int i = 0; i < clock_count; i++) {
            fail_clock = i;
            CHECK(macro_runtime_resume(dev) == -5);
            expect_idle();
        }
        fail_clock = -1;
    } else if (!strcmp(scenario, "cache-error")) {
        fail_sync = 1;
        CHECK(macro_runtime_resume(dev) == -74);
        expect_idle();
        fail_sync = 0;
    }
    for (int i = 0; i < 100; i++) {
        CHECK(macro_runtime_resume(dev) == 0);
        CHECK(!cache.cache_only && !cache.dirty);
        CHECK(macro_runtime_suspend(dev) == 0);
        expect_idle();
    }
    /* SM8250 VA has no NPL clock; the optional path must be balanced too. */
    if (!strcmp(kind, "va")) {
        macro.has_npl_clk = false;
        macro.npl = NULL;
        clock_count = 3;
        CHECK(macro_runtime_resume(dev) == 0);
        CHECK(macro_runtime_suspend(dev) == 0);
        expect_idle();
    }
    printf("PASS: %s/%s\n", kind, scenario);
    return 0;
}
