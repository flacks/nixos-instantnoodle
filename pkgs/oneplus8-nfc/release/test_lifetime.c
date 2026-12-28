// SPDX-License-Identifier: GPL-2.0
/* Exercise the actual transaction in a fresh process for each simulated boot. */
#include <stdbool.h>
#include <stdint.h>

enum op8_index {
	OP8_RSC, OP8_CLK, OP8_BANK, OP8_USB, OP8_PHY,
	OP8_L12, OP8_S5, OP8_XO, OP8_CLUSTER, OP8_NODES
};
enum { SYSTEM_RUNNING, DL_DEV_DRIVER_BOUND = 4, RPMH_LN_BB_CLK3_A = 5 };
enum { PM_SUSPEND_PREPARE = 1, PM_HIBERNATION_PREPARE, PM_RESTORE_PREPARE };
struct notifier_block {
	int (*notifier_call)(struct notifier_block *, unsigned long, void *);
};
struct module { bool held; };
struct device_node { int index; };
struct op8_board { struct device_node *node[OP8_NODES]; };
struct of_phandle_args { struct device_node *np; int args_count, args[1]; };
struct device_driver { const char *name; struct module *owner; };
struct device {
	struct device *parent;
	void *pm_domain;
	struct device_node *of_node;
	struct device_driver *driver;
	struct { int status; } links;
	bool locked, held;
};
struct platform_device { struct device dev; };
static struct platform_device devices[OP8_NODES];
#define provider devices[OP8_CLK].dev
#define OP8_TEST_PLATFORM
#define main owner_checks
#include "test_owner.c"
#undef main
#undef provider

#define PTR_ERR(p) ((intptr_t)(p))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define READ_ONCE(v) (v)
#define NOTIFY_DONE 0
#define notifier_from_errno(e) (e)

enum problem {
	CLEAN, SHUTTING_DOWN, BOARD_FAIL, PM_REGISTER, FALLBACK_XO,
	MISSING, CONTENDED, DETACHING, UNBOUND, NOT_REGISTERED, BAD_NODE,
	NO_DRIVER, WRONG_DRIVER, BAD_PARENT, NO_MODULE, EXTRA_MODULE,
	NO_RSC_DATA, MODULE_GOING, USB_IDLE, USB_DISABLED, STALE_CLOCK,
	ACTIVE_ERR, XO_ERR, XO_MISMATCH, CONSUMER_ERR, LDO_ERR, PM_REMOVE, LOST_RAIL,
	NO_DOMAIN, RSC_DISABLED, RSC_ERROR,
	FREEZABLE, TRANSITION, LATE_QUEUE, LATE_XO, LATE_RAIL, LATE_HOLD,
};
static enum problem problem;
static int target, system_state, locked;
static struct device_node nodes[OP8_NODES];
static struct module phy;
static struct device consumer;
static struct device_driver drivers[] = {
	{ "rpmh", NULL }, { "clk-rpmh", NULL }, { "qcom-rpmh-regulator", NULL },
	{ "dwc3-qcom", NULL }, { "qcom-snps-hs-femto-v2-phy", &phy },
};
static struct notifier_block *guard;
static struct clk xo_handle;
static bool tree, runtime, cluster, got_ao, got_xo, got_supply;
static unsigned int steps;

static struct mutex system_transition_mutex;
#define sleep_lock system_transition_mutex.locked
#define PF_NOFREEZE 4
static struct { unsigned int flags; } worker;
#define current (&worker)

static int op8_board_get(struct op8_board *b)
{
	assert(sleep_lock && !tree && !locked && !guard);
	tree = true;
	for (int i = 0; i < OP8_NODES; i++) {
		nodes[i].index = i;
		b->node[i] = &nodes[i];
	}
	return problem == BOARD_FAIL ? -ENOENT : 0;
}

static void op8_board_put(struct op8_board *b)
{
	assert(sleep_lock && tree && !locked);
	tree = false;
}

static int register_pm_notifier(struct notifier_block *nb)
{
	assert(!guard && sleep_lock && tree && !locked);
	if (problem == PM_REGISTER)
		return -ENOMEM;
	guard = nb;
	return 0;
}

static int unregister_pm_notifier(struct notifier_block *nb)
{
	assert(nb == guard && sleep_lock && tree && !locked && !runtime);
	if (problem == PM_REMOVE)
		return -ENOENT;
	guard = NULL;
	return 0;
}

static struct platform_device *of_find_device_by_node(struct device_node *node)
{
	int i = node->index;
	struct device *d = &devices[i].dev;

	assert(sleep_lock && tree && guard && !d->held);
	if (i == OP8_XO) {
		if (problem != FALLBACK_XO)
			return NULL;
	} else {
		assert(i == locked && i <= OP8_PHY);
		if (i == target && problem == MISSING)
			return NULL;
		d->pm_domain = problem == NO_DOMAIN ? NULL : d;
		d->driver = &drivers[i];
		d->links.status = DL_DEV_DRIVER_BOUND;
		d->parent = &devices[OP8_RSC].dev;
		if (i == target) {
			switch (problem) {
			case DETACHING: d->links.status--; break;
			case BAD_NODE: node = &nodes[OP8_XO]; break;
			case NO_DRIVER: d->driver = NULL; break;
			case WRONG_DRIVER: d->driver->name = "other"; break;
			case BAD_PARENT: d->parent = NULL; break;
			case NO_MODULE: d->driver->owner = NULL; break;
			case EXTRA_MODULE: d->driver->owner = &phy; break;
			default: break;
			}
		}
	}
	d->of_node = node;
	d->held = true;
	return &devices[i];
}

static void put_device(struct device *d)
{
	assert(sleep_lock && d->held && !d->locked);
	d->held = false;
}

static bool device_trylock(struct device *d)
{
	assert(d->held && sleep_lock);
	if (d->locked || (problem == CONTENDED && d == &devices[target].dev))
		return false;
	d->locked = true;
	locked++;
	return true;
}

static void device_unlock(struct device *d)
{
	assert(sleep_lock && d->held && d->locked && d == &devices[--locked].dev);
	d->locked = false;
}

static bool device_is_bound(struct device *d)
{
	assert(d->locked);
	return !(problem == UNBOUND && d == &devices[target].dev);
}

static bool device_is_registered(struct device *d)
{
	assert(d->locked);
	return !(problem == NOT_REGISTERED && d == &devices[target].dev);
}

static void *dev_get_drvdata(struct device *d)
{
	assert(d == &devices[OP8_RSC].dev && d->locked);
	return problem == NO_RSC_DATA ? NULL : d;
}

static bool try_module_get(struct module *m)
{
	assert(m == &phy && !m->held && devices[OP8_PHY].dev.locked);
	if (problem == MODULE_GOING)
		return false;
	m->held = true;
	return true;
}

static void module_put(struct module *m)
{
	assert(m == &phy && m->held && !runtime && devices[OP8_PHY].dev.locked);
	m->held = false;
}

static int pm_runtime_get_if_active(struct device *d)
{
	assert(!runtime && phy.held && d == &devices[OP8_USB].dev && d->locked);
	if (problem == USB_IDLE || problem == USB_DISABLED)
		return problem == USB_IDLE ? 0 : -EINVAL;
	runtime = true;
	return 1;
}

static bool pm_runtime_enabled(struct device *d)
{
	assert(d == &devices[OP8_RSC].dev && d->locked && runtime);
	return problem != RSC_DISABLED;
}

static int pm_runtime_resume_and_get(struct device *d)
{
	assert(d == &devices[OP8_RSC].dev && d->locked && runtime && !cluster);
	if (problem == RSC_ERROR)
		return -EIO;
	cluster = true;
	return 0;
}

static void pm_runtime_put(struct device *d)
{
	if (d == &devices[OP8_RSC].dev) {
		assert(cluster && runtime && d->locked && !got_xo && !got_ao && !got_supply);
		cluster = false;
		return;
	}
	assert(!cluster);
	assert(runtime && d == &devices[OP8_USB].dev && d->locked && phy.held);
	assert(!got_xo && !got_ao && !got_supply && !consumer.held);
	runtime = false;
}

static struct clk *of_clk_get_from_provider(struct of_phandle_args *spec)
{
	assert(cluster && runtime && !rpmh_clk_lock.locked && !got_xo);
	if (spec->np == &nodes[OP8_CLK]) {
		assert(!got_ao && spec->args_count == 1 && spec->args[0] == 5);
		if (problem == ACTIVE_ERR)
			return ERR_PTR(-ENXIO);
		got_ao = true;
		return &child;
	}
	assert(got_ao && spec->np == &nodes[OP8_XO] && !spec->args_count);
	if (problem == XO_ERR)
		return ERR_PTR(-ENXIO);
	got_xo = true;
	xo_handle = xo;
	if (problem == XO_MISMATCH)
		xo_handle.hw = NULL;
	return &xo_handle;
}

static bool clk_is_match(struct clk *a, struct clk *b)
{
	return a && b && a->hw == b->hw;
}

static void clk_put(struct clk *c)
{
	assert(!consumer.held && runtime && got_ao);
	if (c == &xo_handle) {
		assert(got_xo);
		got_xo = false;
	} else {
		assert(!got_xo && c == &child);
		got_ao = false;
	}
}

static struct device *root_device_register(const char *name)
{
	assert(got_xo && got_ao && !consumer.held && !strcmp(name, "op8-nfc-release"));
	if (problem == CONSUMER_ERR)
		return ERR_PTR(-ENOMEM);
	consumer.held = true;
	return &consumer;
}

static void root_device_unregister(struct device *d)
{
	assert(d == &consumer && d->held && !got_supply && !rail.voted);
	d->held = false;
}

static struct regulator *of_regulator_get_optional(struct device *d,
						  struct device_node *n, const char *key)
{
	assert(d == &consumer && d->held && !got_supply && n == &nodes[OP8_PHY]);
	assert(!strcmp(key, "vdda18"));
	if (problem == LDO_ERR)
		return ERR_PTR(-ENODEV);
	got_supply = true;
	return &rail;
}

static void regulator_put(struct regulator *r)
{
	assert(got_supply && r == &rail && !r->voted && !*owned && !outstanding);
	got_supply = false;
}

#include "lifetime.h"

static void check_window(char event_id)
{
	assert(op8_run_lock.locked && guard && sleep_lock && tree);
	assert(cluster && runtime && phy.held && got_xo && got_ao && got_supply && consumer.held);
	for (int i = OP8_RSC; i <= OP8_PHY; i++)
		assert(!device_trylock(&devices[i].dev));
	assert(op8_run_once() == -EBUSY);
	if ((problem == LATE_XO && event_id == 'C') ||
	    (problem == LATE_RAIL && event_id == 'L') ||
	    (problem == LATE_HOLD && event_id == '*'))
		now = 250000;
	if (problem == LOST_RAIL && event_id == 'X')
		lost_power = true;
	steps++;
}

static void exercise(enum problem p, int index, enum fault f, int expected, bool hold)
{
	problem = p;
	target = index;
	system_state = p == SHUTTING_DOWN ? 1 : SYSTEM_RUNNING;
	fault = f;
	bind_clocks();
	if (p == STALE_CLOCK)
		ao.dev = regular.dev = &devices[OP8_BANK].dev;
	current->flags = p == FREEZABLE ? 0 : PF_NOFREEZE;
	sleep_lock = p == TRANSITION;
	if (p == LATE_QUEUE)
		now = 250000;
	owned = &op8_hold.retained;
	on_event = check_window;
	assert(op8_run_once() == expected);
	assert(sleep_lock == (p == TRANSITION));
	sleep_lock = false;
	if (p == LATE_XO)
		assert(!strcmp(trace, "PCXQ"));
	if (p == LATE_RAIL)
		assert(!strcmp(trace, "PCLQ"));
	if (p == LATE_HOLD)
		assert(!strcmp(trace, "PCL+WA*-RIDXQ"));
	assert(!locked && !sleep_lock && !tree && !op8_run_lock.locked && !op8_session.locked);
	assert(cluster == hold && runtime == hold && phy.held == hold && *owned == hold);
	assert(got_ao == hold && got_xo == hold && consumer.held == hold && got_supply == hold);
	assert(!!guard == (hold || p == PM_REMOVE));
	assert(!!steps == (p == CLEAN || p == PM_REMOVE || p == LOST_RAIL ||
			   p == LATE_XO || p == LATE_RAIL || p == LATE_HOLD));
	for (int i = 0; i < OP8_NODES; i++) {
		struct device *d = &devices[i].dev;

		assert(!d->locked && d->held == (hold && i <= OP8_PHY));
		/* The diagnostic must never use the old binding again. */
		d->driver = NULL;
		d->links.status = 0;
	}
	if (outstanding) {
		assert(hold);
		outstanding->done = true;
	}
	if (guard) {
		for (int i = PM_SUSPEND_PREPARE; i <= PM_RESTORE_PREPARE; i++)
			assert(guard->notifier_call(guard, i, NULL) == (hold ? -EBUSY : NOTIFY_DONE));
		assert(guard->notifier_call(guard, 99, NULL) == NOTIFY_DONE);
	}
	assert(op8_run_once() == -EBUSY && op8_hold.retained == hold);
	assert(!op8_run_lock.locked && !sleep_lock && !tree && !locked);
}

static unsigned int cases;

static void one(enum problem p, int index, enum fault f, int expected, bool hold)
{
	int status;
	pid_t pid = fork();

	assert(pid >= 0);
	if (!pid) {
		exercise(p, index, f, expected, hold);
		_exit(0);
	}
	assert(waitpid(pid, &status, 0) == pid);
	assert(WIFEXITED(status) && !WEXITSTATUS(status));
	cases++;
}

int main(void)
{
	one(CLEAN, 0, NONE, 0, false);
	one(FREEZABLE, 0, NONE, -EBUSY, false);
	one(TRANSITION, 0, NONE, -EBUSY, false);
	one(LATE_QUEUE, 0, NONE, -ETIMEDOUT, false);
	one(LATE_XO, 0, NONE, -ETIMEDOUT, false);
	one(LATE_RAIL, 0, NONE, -ETIMEDOUT, true);
	one(LATE_HOLD, 0, NONE, 0, false);
	one(SHUTTING_DOWN, 0, NONE, -EBUSY, false);
	one(BOARD_FAIL, 0, NONE, -ENOENT, false);
	one(PM_REGISTER, 0, NONE, -ENOMEM, false);
	one(FALLBACK_XO, 0, NONE, -ENODEV, false);
	for (int i = OP8_RSC; i <= OP8_PHY; i++)
		for (enum problem p = MISSING; p <= WRONG_DRIVER; p++)
			one(p, i, NONE, p == CONTENDED ? -EBUSY : -ENODEV, false);
	one(BAD_PARENT, OP8_CLK, NONE, -ENODEV, false);
	one(BAD_PARENT, OP8_BANK, NONE, -ENODEV, false);
	for (int i = OP8_RSC; i < OP8_PHY; i++)
		one(EXTRA_MODULE, i, NONE, -ENODEV, false);
	one(NO_MODULE, OP8_PHY, NONE, -ENODEV, false);
	one(NO_RSC_DATA, OP8_RSC, NONE, -ENODEV, false);
	one(MODULE_GOING, 0, NONE, -ENODEV, false);
	one(USB_IDLE, 0, NONE, -EAGAIN, false);
	one(USB_DISABLED, 0, NONE, -EAGAIN, false);
	one(NO_DOMAIN, 0, NONE, -EOPNOTSUPP, false);
	one(RSC_DISABLED, 0, NONE, -EOPNOTSUPP, false);
	one(RSC_ERROR, 0, NONE, -EIO, false);
	one(STALE_CLOCK, 0, NONE, -ENODEV, false);
	one(ACTIVE_ERR, 0, NONE, -ENXIO, false);
	one(XO_ERR, 0, NONE, -ENXIO, false);
	one(XO_MISMATCH, 0, NONE, -ENODEV, false);
	one(CONSUMER_ERR, 0, NONE, -ENOMEM, false);
	one(LDO_ERR, 0, NONE, -ENODEV, false);
	one(PM_REMOVE, 0, NONE, -EIO, false);
	one(LOST_RAIL, 0, NONE, -EIO, true);
	one(CLEAN, 0, PREPARE, -EIO, false);
	one(CLEAN, 0, ENABLE, -EAGAIN, false);
	one(CLEAN, 0, ON_BUSY, -EBUSY, true);
	one(CLEAN, 0, OFF_BUSY, -EBUSY, true);
	one(CLEAN, 0, ON_LOST, -ETIMEDOUT, true);
	one(CLEAN, 0, OFF_LOST, -ETIMEDOUT, true);
	one(CLEAN, 0, OFF_LATE, -ETIMEDOUT, true);
	one(CLEAN, 0, OFF_BAD, -EIO, true);
	one(CLEAN, 0, DISABLE, -EIO, true);
	one(CLEAN, 0, DROPPED, -EIO, true);
	printf("%u BB3 lifetime cases passed\n", cases);
	return 0;
}
