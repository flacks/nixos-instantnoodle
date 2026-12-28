// SPDX-License-Identifier: GPL-2.0
/* test_handoff.py supplies unmodified Linux count and runtime PM functions. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __used __attribute__((used))
#define noinline __attribute__((noinline))
typedef long long ktime_t;
static ktime_t now;
#define ktime_get_boottime() now
#define ktime_before(a, b) ((a) < (b))

struct device_node { int id; };
enum { RPM_SUSPENDED, RPM_ACTIVE, RPM_RESUMING, RPM_SUSPENDING };
struct dev_pm_info {
	int runtime_status, disable_depth;
	bool ignore_children;
	bool lock, runtime_auto, request_pending, deferred_resume, idle_notification;
	int usage_count, child_count, runtime_error;
};
#define IS_ERR_OR_NULL(p) (!(p) || (p) == (void *)-1)
#define atomic_read(p) (*(p))
#define atomic_inc(p) (++*(p))
#define atomic_inc_not_zero(p) ((*(p) != 0) && ++*(p))
struct device {
	struct dev_pm_info power;
	struct device_node *of_node;
};
struct constraints {
	bool always_on;
	int min_uV, max_uV;
};
struct regulator_dev {
	struct device dev;
	struct constraints *constraints;
	struct regulator *supply, *consumer_list;
	struct { unsigned int n_coupled; } coupling_desc;
	struct { bool base; } mutex;
	unsigned int use_count;
};
struct regulator {
	struct regulator_dev *rdev;
	struct device *dev;
	struct regulator *next;
	const char *supply_name;
	unsigned int enable_count, deferred_disables;
	int uA_load;
	bool always_on, bypass;
};

static struct device usb, phy, consumer;
static struct device_node ldo;
static struct regulator_dev rail;
static struct regulator parent, host, nfc;
static struct constraints limits;
static unsigned int attempts;
static bool external_lock;

static int puts_seen;
static bool contended;
static void pm_runtime_put(struct device *dev)
{
	assert(dev == &usb && !dev->power.lock && rail.mutex.base == external_lock);
	assert(dev->power.usage_count > 0);
	dev->power.usage_count--;
	puts_seen++;
}

static bool try_lock(bool *lock)
{
	if (*lock)
		return false;
	*lock = true;
	return true;
}

static void unlock(bool *lock)
{
	assert(*lock);
	*lock = false;
}

static bool delayed;
static bool try_regulator(void)
{
	if (delayed)
		now++;
	return try_lock(&rail.mutex.base);
}

#define spin_lock_irqsave(lock, flags) do { (flags) = 0; assert(try_lock(lock)); } while (0)
#define spin_trylock_irqsave(lock, flags) ((flags) = 0, !contended && try_lock(lock))
#define spin_unlock_irqrestore(lock, flags) ((void)(flags), unlock(lock))
#define trace_rpm_usage(dev, value) assert((dev)->power.lock)
#include "runtime.inc"

#define ww_mutex_trylock(m, ctx) try_regulator()
#define ww_mutex_unlock(m) unlock(&(m)->base)
#define list_for_each_entry(p, head, field) for ((p) = *(head); (p); (p) = (p)->next)
#define lockdep_assert_held_once(lock) assert(*(lock))
#define WARN(condition, ...) (!!(condition))
#define rdev_err(...) abort()
#define NOTIFY_STOP_MASK 0x8000
/* A provider, parent, voltage balance, load or notification call fails the run. */
static int unexpected(void) { abort(); }
#define _regulator_is_enabled(...) unexpected()
#define _regulator_do_enable(...) unexpected()
#define _regulator_do_disable(...) unexpected()
#define _notifier_call_chain(...) unexpected()
#define regulator_ops_is_valid(...) unexpected()
#define regulator_balance_voltage(...) unexpected()
#define drms_uA_update(r) ((void)(r), unexpected())
static int _regulator_disable(struct regulator *regulator);
#include "regulator-core.inc"
#include "handoff.h"

static struct op8_handoff s;

static void setup(void)
{
	now = 10;
	delayed = external_lock = contended = false;
	usb = (struct device){ .power.runtime_status = RPM_ACTIVE, .power.usage_count = 1 };
	limits = (struct constraints){ .min_uV = 1800000, .max_uV = 1800000 };
	parent = (struct regulator){ .enable_count = 1 };
	host = (struct regulator){ .dev = &phy, .rdev = &rail, .enable_count = 1,
				   .supply_name = "88e3000.phy-vdda18" };
	nfc = (struct regulator){ .dev = &consumer, .rdev = &rail, .next = &host,
				  .supply_name = "op8-nfc-handoff-vdda18" };
	rail = (struct regulator_dev){
		.supply = &parent, .consumer_list = &nfc, .constraints = &limits,
		.coupling_desc.n_coupled = 1, .use_count = 1, .dev.of_node = &ldo,
	};
	s = (struct op8_handoff){
		.vote = &nfc, .consumer = &consumer, .phy = &phy, .usb = &usb,
		.ldo = &ldo, .deadline = 20,
	};
}

static void step(enum op8_action action, bool idle, int expected, enum op8_stage stage)
{
	unsigned int peer_count = host.enable_count;
	int usage = usb.power.usage_count;

	assert(op8_handoff_step(&s, action, idle) == expected);
	assert(s.stage == stage);
	assert(usb.power.usage_count == usage && !usb.power.lock);
	assert(rail.mutex.base == external_lock);
	assert(parent.enable_count == 1 && host.enable_count == peer_count);
	assert(nfc.enable_count == (unsigned int)(stage == OP8_SHARED || stage == OP8_SOLE ||
					   stage == OP8_RETAIN));
	assert(rail.use_count == nfc.enable_count + peer_count);
	attempts++;
}

static void transition(bool wake)
{
	assert(pm_runtime_active(&usb) != wake);
	assert(try_lock(&rail.mutex.base));
	assert(!(wake ? _regulator_enable(&host) : _regulator_disable(&host)));
	unlock(&rail.mutex.base);
	usb.power.runtime_status = wake ? RPM_ACTIVE : RPM_SUSPENDED;
	usb.power.runtime_auto = !wake;
	usb.power.usage_count = wake;
	assert(rail.use_count == 1u + wake && nfc.enable_count == 1);
}

static void cycle(void)
{
	setup();
	step(OP8_RETURN, true, -EINVAL, OP8_NEW);
	step(OP8_TAKE, false, -EPERM, OP8_NEW);
	step(OP8_TAKE, true, 0, OP8_SHARED);
	step(OP8_TAKE, true, -EINVAL, OP8_SHARED);
	step(OP8_OBSERVE, true, -EAGAIN, OP8_SHARED);
	transition(false);
	step(OP8_RETURN, true, -EAGAIN, OP8_SHARED);
	contended = true;
	step(OP8_OBSERVE, true, -EBUSY, OP8_SHARED);
	contended = false;
	step(OP8_OBSERVE, false, -EPERM, OP8_SHARED);
	step(OP8_OBSERVE, true, 0, OP8_SOLE);
	step(OP8_OBSERVE, true, -EINVAL, OP8_SOLE);
	step(OP8_RETURN, true, -EAGAIN, OP8_SOLE);
	/* PM resumed without a corresponding PHY enable. */
	usb.power.runtime_status = RPM_ACTIVE;
	usb.power.runtime_auto = false;
	usb.power.usage_count = 1;
	step(OP8_RETURN, true, -EAGAIN, OP8_SOLE);
	usb.power.runtime_status = RPM_SUSPENDED;
	transition(true);
	step(OP8_RETURN, false, -EPERM, OP8_SOLE);
	/* Lost the peer again between requests. */
	transition(false);
	step(OP8_RETURN, true, -EAGAIN, OP8_SOLE);
	transition(true);
	step(OP8_RETURN, true, 0, OP8_DONE);
	step(OP8_RETURN, true, -EINVAL, OP8_DONE);
	step(OP8_TAKE, true, -EINVAL, OP8_DONE);
}

static void deadlines(void)
{
	setup();
	now = 19;
	delayed = true;
	step(OP8_TAKE, true, -ETIMEDOUT, OP8_NEW);
	setup();
	step(OP8_TAKE, true, 0, OP8_SHARED);
	step(OP8_RETURN, true, -ECANCELED, OP8_ABORTED);
	step(OP8_TAKE, true, -EINVAL, OP8_ABORTED);
	for (int sample = 0; sample < 2; sample++) {
		setup();
		step(OP8_TAKE, true, 0, OP8_SHARED);
		transition(false);
		now = 19;
		delayed = !sample;
		step(OP8_OBSERVE, true, sample ? 0 : -ETIMEDOUT, sample ? OP8_SOLE : OP8_SHARED);
		now = 21;
		transition(true);
		step(OP8_RETURN, true, -ETIMEDOUT, OP8_ABORTED);
		step(OP8_RETURN, true, -EINVAL, OP8_ABORTED);
	}
}

static void reject(bool drop)
{
	enum op8_stage expected = drop ? OP8_SOLE : OP8_NEW;
	enum op8_action action = drop ? OP8_RETURN : OP8_TAKE;
	struct regulator extra = { .rdev = &rail };

	setup();
	if (drop) {
		step(OP8_TAKE, true, 0, OP8_SHARED);
		transition(false);
		step(OP8_OBSERVE, true, 0, OP8_SOLE);
		transition(true);
	}
	external_lock = rail.mutex.base = true;
	step(action, true, -EBUSY, expected);
	external_lock = rail.mutex.base = false;
	contended = true;
	step(action, true, -EBUSY, expected);
	contended = false;
#define REFUSE(field, bad) do { \
	typeof(field) saved = (field); \
	(field) = (bad); \
	step(action, true, -EAGAIN, expected); \
	(field) = saved; \
} while (0)
	REFUSE(usb.power.disable_depth, 1);
	REFUSE(usb.power.runtime_status, RPM_SUSPENDING);
	REFUSE(usb.power.runtime_status, RPM_RESUMING);
	REFUSE(usb.power.usage_count, 0);
	REFUSE(usb.power.usage_count, 2);
	REFUSE(usb.power.runtime_auto, true);
	REFUSE(usb.power.runtime_error, -EIO);
	REFUSE(usb.power.child_count, 1);
	int before = puts_seen;
	usb.power.usage_count = 0;
	REFUSE(usb.power.child_count, 1);
	assert(puts_seen == before + 1);
	usb.power.ignore_children = true;
	REFUSE(usb.power.child_count, 1);
	assert(puts_seen == before + 1);
	usb.power.ignore_children = false;
	usb.power.usage_count = 1;
	REFUSE(usb.power.request_pending, true);
	REFUSE(usb.power.deferred_resume, true);
	REFUSE(usb.power.idle_notification, true);
	REFUSE(nfc.dev, &phy);
	REFUSE(nfc.supply_name, "bad");
	REFUSE(nfc.uA_load, 1);
	REFUSE(nfc.bypass, true);
	REFUSE(nfc.deferred_disables, 1);
	REFUSE(nfc.always_on, true);
	REFUSE(host.dev, &consumer);
	REFUSE(host.uA_load, 1);
	REFUSE(host.supply_name, "wrong-phy-vdda18");
	REFUSE(host.next, &extra);
	REFUSE(nfc.next, NULL);
	REFUSE(rail.dev.of_node, NULL);
	REFUSE(rail.constraints, NULL);
	REFUSE(rail.supply, NULL);
	REFUSE(limits.min_uV, 1700000);
	REFUSE(limits.max_uV, 1900000);
	REFUSE(limits.always_on, true);
	REFUSE(rail.coupling_desc.n_coupled, 2);
#undef REFUSE
	/* An unrelated, missing, or multiply enabled peer is not valid. */
	host.enable_count++;
	assert(op8_handoff_step(&s, action, true) == -EAGAIN);
	host.enable_count--;
	rail.use_count++;
	assert(op8_handoff_step(&s, action, true) == -EAGAIN);
	rail.use_count--;
	step(action, true, 0, drop ? OP8_DONE : OP8_SHARED);
}

static void expiry(void)
{
	for (int reason = 0; reason < 4; reason++) {
		setup();
		step(OP8_TAKE, true, 0, OP8_SHARED);
		transition(false);
		usb.power.request_pending = true;
		step(OP8_OBSERVE, true, -EAGAIN, OP8_SHARED);
		usb.power.request_pending = false;
		usb.power.runtime_error = -EIO;
		step(OP8_OBSERVE, true, -EAGAIN, OP8_SHARED);
		usb.power.runtime_error = 0;
		step(OP8_OBSERVE, true, 0, OP8_SOLE);
		if (reason)
			transition(true);
		if (reason == 1)
			host.deferred_disables++;
		if (reason == 2)
			external_lock = rail.mutex.base = true;
		now = 20;
		step(OP8_RETURN, reason != 3, -ETIMEDOUT, OP8_RETAIN);
		external_lock = rail.mutex.base = false;
		step(OP8_RETURN, true, -EINVAL, OP8_RETAIN);
	}
}

int main(void)
{
	setup();
	assert(op8_handoff_step(NULL, OP8_TAKE, true) == -EINVAL);
	s.vote = (void *)-1;
	step(OP8_TAKE, true, -EINVAL, OP8_NEW);
	cycle();
	deadlines();
	reject(false);
	reject(true);
	expiry();
	printf("L12A handoff passed %u steps with zero provider calls\n", attempts);
	return 0;
}
