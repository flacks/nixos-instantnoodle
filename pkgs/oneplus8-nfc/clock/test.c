// SPDX-License-Identifier: GPL-2.0
/* Exercise clock.c directly. No hardware or kernel is involved. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <dt-bindings/clock/qcom,rpmh.h>

#define __init
#define __exit
#define MODULE_DESCRIPTION(...)
#define MODULE_LICENSE(...)
#define MODULE_PARM_DESC(...)
#define module_param(...)
#define module_param_cb(...)
#define module_init(...)
#define module_exit(...)
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define PTR_ERR(p) ((intptr_t)(p))
typedef uint32_t u32;

struct kernel_param { int unused; };
struct kernel_param_ops {
	int (*set)(const char *, const struct kernel_param *);
	int (*get)(char *, const struct kernel_param *);
};
static int param_get_bool(char *buf, const struct kernel_param *kp) { return 0; }

struct device_node { const char *compatible; };
struct device_driver { const char *name; };
struct device {
	struct device_node *of_node;
	struct device_driver *driver;
	bool locked;
};
struct platform_device { struct device dev; };
struct of_phandle_args { struct device_node *np; int args_count; u32 args[1]; };

static struct device_node node = { "qcom,sm8250-rpmh-clk" };
static struct device_driver driver = { "clk-rpmh" };
static struct platform_device provider;
static int nodes, devices, sleep_lock;

enum fault {
	GOOD, BOARD, ADDRESS, SLAVE, NO_NODE, DISABLED, WRONG_TYPE, NO_CELLS,
	CELLS, NO_DEVICE, BUSY, UNBOUND, NO_DRIVER, WRONG_DRIVER, ALIAS,
	PREPARE_ERROR, NOT_LATCHED, PEER_EARLY,
	/* Exercise these independently for the regular and active clocks. */
	LOOKUP, NULL_CLK, NO_HW, NAME, RATE, NO_PARENT, PARENT_ERROR,
	PARENT_NAME, PARENT_RATE, PREPARED, OVERLAP, END
};
static enum fault fail;

enum cmd_db_hw_type { CMD_DB_HW_ARC = 3, CMD_DB_HW_VRM = 4 };
static u32 cmd_db_read_addr(const char *id)
{
	assert(!strcmp(id, "lnbclka3"));
	return fail == ADDRESS ? 0x42800 : 0x42900;
}
static enum cmd_db_hw_type cmd_db_read_slave_id(const char *id)
{
	assert(!strcmp(id, "lnbclka3"));
	return fail == SLAVE ? CMD_DB_HW_ARC : CMD_DB_HW_VRM;
}
static bool of_machine_is_compatible(const char *s)
{
	return fail != BOARD && !strcmp(s, "oneplus,instantnoodle");
}
static struct device_node *of_find_node_by_path(const char *path)
{
	assert(!strcmp(path, "/soc@0/rsc@18200000/clock-controller"));
	if (fail == NO_NODE) return NULL;
	assert(!nodes);
	++nodes;
	return &node;
}
static void of_node_put(struct device_node *n)
{
	assert(n == &node && nodes == 1 && !devices);
	--nodes;
}
static bool of_device_is_available(struct device_node *n)
{
	assert(n == &node && nodes);
	return fail != DISABLED;
}
static bool of_device_is_compatible(struct device_node *n, const char *s)
{
	assert(n == &node && nodes);
	return fail != WRONG_TYPE && !strcmp(n->compatible, s);
}
static int of_property_read_u32(struct device_node *n, const char *s, u32 *v)
{
	assert(n == &node && nodes && !strcmp(s, "#clock-cells"));
	*v = fail == CELLS ? 2 : 1;
	return fail == NO_CELLS ? -EINVAL : 0;
}
static struct platform_device *of_find_device_by_node(struct device_node *n)
{
	assert(n == &node && nodes && !devices);
	if (fail == NO_DEVICE) return NULL;
	++devices;
	return &provider;
}
static void put_device(struct device *d)
{
	assert(d == &provider.dev && devices == 1 && !d->locked && sleep_lock);
	--devices;
}
static unsigned int lock_system_sleep(void)
{
	assert(!sleep_lock);
	++sleep_lock;
	return 42;
}
static void unlock_system_sleep(unsigned int flags)
{
	assert(sleep_lock == 1 && flags == 42 && !provider.dev.locked && !devices && !nodes);
	--sleep_lock;
}
static bool device_trylock(struct device *d)
{
	assert(d == &provider.dev && devices && !d->locked && sleep_lock);
	if (fail == BUSY) return false;
	d->locked = true;
	return true;
}
static bool device_is_bound(struct device *d)
{
	assert(d == &provider.dev && d->locked);
	return fail != UNBOUND;
}

struct clk_hw { bool other; };
struct clk {
	const char *name;
	unsigned long rate;
	struct clk *parent;
	struct clk_hw hw;
	bool held;
};
static struct clk regular, active, xo, *target;
static unsigned int lookups, attempts, sleeps, releases;
static bool voted, combined;

static void device_unlock(struct device *d)
{
	assert(d == &provider.dev && d->locked && sleep_lock);
	assert(!voted && !regular.held && !active.held);
	d->locked = false;
}

static struct clk *of_clk_get_from_provider(struct of_phandle_args *spec)
{
	struct clk *c = lookups ? &active : &regular;

	assert(provider.dev.locked && spec->np == &node && spec->args_count == 1);
	assert(lookups < 2 && spec->args[0] ==
	       (lookups ? RPMH_LN_BB_CLK3_A : RPMH_LN_BB_CLK3));
	assert(!lookups || regular.held);
	++lookups;
	if (c == target && fail == LOOKUP) return (struct clk *)(intptr_t)-EAGAIN;
	if (c == target && fail == NULL_CLK) return NULL;
	c->held = true;
	return c;
}
static void clk_put(struct clk *c)
{
	assert(c->held && !voted && provider.dev.locked);
	assert(c == &active || (c == &regular && !active.held));
	c->held = false;
}
static struct clk_hw *__clk_get_hw(struct clk *c)
{
	assert(c->held);
	if (c == target && fail == NO_HW) return NULL;
	return fail == ALIAS ? &regular.hw : &c->hw;
}
static struct clk *clk_get_parent(struct clk *c)
{
	assert(c->held);
	if (c == target && fail == NO_PARENT) return NULL;
	if (c == target && fail == PARENT_ERROR) return (struct clk *)(intptr_t)-EIO;
	return c->parent;
}
static const char *__clk_get_name(const struct clk *c) { return c->name; }
static unsigned long clk_get_rate(struct clk *c) { return c->rate; }
static bool clk_hw_is_prepared(const struct clk_hw *hw)
{
	assert(regular.held && active.held);
	assert(hw == &regular.hw || hw == &active.hw);
	return hw->other || (hw == &active.hw && voted && fail != NOT_LATCHED);
}
static int clk_prepare_enable(struct clk *c)
{
	assert(c == &active && !voted && regular.held && active.held);
	assert(!regular.hw.other && !active.hw.other && !attempts);
	++attempts;
	if (fail == PREPARE_ERROR) return -ETIMEDOUT;
	voted = true;
	if (fail == PEER_EARLY) regular.hw.other = true;
	return 0;
}
static void msleep(unsigned int ms)
{
	assert(ms == (combined ? 500 : 100) && voted && provider.dev.locked && !sleeps);
	++sleeps;
	if (fail == OVERLAP) target->hw.other = true;
}
static void clk_disable_unprepare(struct clk *c)
{
	assert(c == &active && voted && !releases);
	voted = false;
	++releases;
}

#include "clock.c"

static void exercise(enum fault fault, struct clk *which)
{
	struct clk other_parent;
	int rc;

	fail = fault;
	target = which;
	arm = true;
	completed = false;
	lookups = attempts = sleeps = releases = 0;
	driver.name = fail == WRONG_DRIVER ? "other" : "clk-rpmh";
	provider.dev.driver = fail == NO_DRIVER ? NULL : &driver;
	provider.dev.of_node = &node;
	xo = (struct clk){ .name = "xo_board", .rate = 38400000 };
	regular = (struct clk){ .name = "ln_bb_clk3", .rate = 19200000, .parent = &xo };
	active = (struct clk){ .name = "ln_bb_clk3_ao", .rate = 19200000, .parent = &xo };
	if (fail == NAME) target->name = "ln_bb_clk2";
	if (fail == RATE) target->rate = 38400000;
	if (fail == PARENT_NAME || fail == PARENT_RATE) {
		other_parent = xo;
		if (fail == PARENT_NAME) other_parent.name = "other";
		else other_parent.rate = 19200000;
		target->parent = &other_parent;
	}
	if (fail == PREPARED) target->hw.other = true;
	if (combined) {
		unsigned int flags = lock_system_sleep();

		rc = check_bb3(500);
		unlock_system_sleep(flags);
	} else {
		rc = clock_init();
	}
	assert(fail == GOOD ? rc == 0 : rc < 0);
	assert(completed == (!combined && fail == GOOD));
	if (fail == LOOKUP) assert(rc == -EAGAIN);
	if (fail == PREPARE_ERROR) assert(rc == -ETIMEDOUT);
	/* All resources must already be released before module exit. */
	assert(!nodes && !devices && !sleep_lock && !provider.dev.locked);
	assert(!active.held && !regular.held && !voted);
	if (completed) clock_exit();
	if (fail >= BOARD && fail <= WRONG_DRIVER) assert(!lookups);
	else if ((fail == LOOKUP || fail == NULL_CLK) && target == &regular)
		assert(lookups == 1);
	else assert(lookups == 2);
	assert(sleeps == (fail == GOOD || fail == OVERLAP));
	assert(releases == (sleeps || fail == NOT_LATCHED || fail == PEER_EARLY));
	assert(attempts == (releases || fail == PREPARE_ERROR));
	if (fail == PREPARED || fail == OVERLAP) assert(target->hw.other);
	if (fail == PEER_EARLY) assert(regular.hw.other);
}

int main(void)
{
	assert(result_ops.set("1", NULL) == -EPERM && !completed);
	assert(!arm && clock_init() == -EPERM && !lookups && !attempts);
	for (int mode = 0; mode < 2; ++mode) {
		combined = mode;
		for (int i = GOOD; i < END; ++i) {
			exercise(i, &regular);
			if (i >= LOOKUP) exercise(i, &active);
		}
	}
	printf("Unarmed refusal and %d simulated clock cases passed in both windows\n", END + END - LOOKUP);
	return 0;
}
