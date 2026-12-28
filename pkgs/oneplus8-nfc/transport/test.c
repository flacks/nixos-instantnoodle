// SPDX-License-Identifier: GPL-2.0
/* Compile the actual init/exit and all cleanup paths, without a kernel. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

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
#define I2C_FUNC_I2C 1
#define READ_ONCE(x) (x)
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
	struct device *parent;
	struct device_driver *driver;
	bool locked;
};
struct platform_device { struct device dev; };
struct i2c_adapter { struct device dev; int retries; };
struct i2c_client {
	struct device dev;
	struct i2c_adapter *adapter;
	unsigned int addr, flags;
};

enum failure {
	NONE, BOARD, NODE, STATUS, TYPE, RATE, VENDOR_RATE, PLATFORM, BUSY,
	UNBOUND, ADAPTER, PARENT, WRONG_BUS, FUNCTION, MISSING, DUPLICATE,
	OTHER, HAS_NFC, WRONG_DRIVER, FLAG, MISSING_DT, MISSING_UP, BAD_UP,
	UNBOUND_UP, BUSY_UP, IN_USE, NOT_BOUND, LOST_SLIDER, WRONG_CLIENT,
	AFTER, END, RETRIES, CLOCK_BUSY, CLOCK_TIMEOUT, RETRIES_CHANGED,
	CLIENT_CHANGED, LOST_UP, AFTER_CLOCK, COMBINED_END
};
static enum failure fail;
static struct device_node node, slider;
static struct platform_device controller;
static struct i2c_adapter adapter;
static struct i2c_client base, up, extra, reservation;
static struct device_driver host = {"geni_i2c"}, dummy = {"dummy"};
static struct device_driver hall = {"oneplus8-alert-slider"};
static int nodes, platforms, sleep_lock, adapters, registered, attempts, releases, walks;
static bool of_machine_is_compatible(const char *c)
{
	return fail != BOARD && !strcmp(c, "oneplus,instantnoodle");
}
static struct device_node *of_find_node_by_path(const char *path)
{
	assert(!strcmp(path, "/soc@0/geniqup@9c0000/i2c@984000"));
	if (fail == NODE) return NULL;
	++nodes;
	return &node;
}
static void of_node_put(struct device_node *n) { assert(n == &node); --nodes; }
static bool of_device_is_available(struct device_node *n) { return fail != STATUS; }
static bool of_device_is_compatible(struct device_node *n, const char *s)
{
	return !strcmp(n->compatible, s);
}
static bool of_property_present(struct device_node *n, const char *s)
{
	return (fail == RATE && !strcmp(s, "clock-frequency")) ||
	       (fail == VENDOR_RATE && !strcmp(s, "qcom,clk-freq-out"));
}
static int of_property_read_u32(struct device_node *n, const char *s, u32 *value)
{
	assert(n == &slider && !strcmp(s, "oneplus,up-address"));
	*value = fail == BAD_UP ? 0x28 : 0x19;
	return fail == MISSING_UP ? -EINVAL : 0;
}
static struct platform_device *of_find_device_by_node(struct device_node *n)
{
	assert(n == &node);
	if (fail == PLATFORM) return NULL;
	++platforms;
	return &controller;
}
static void put_device(struct device *d)
{
	assert(!sleep_lock && d == &controller.dev);
	--platforms;
}
static unsigned int lock_system_sleep(void) { assert(!sleep_lock); ++sleep_lock; return 42; }
static void unlock_system_sleep(unsigned int flags)
{
	assert(flags == 42 && !controller.dev.locked && !adapters);
	--sleep_lock;
}
static bool device_trylock(struct device *d)
{
	assert(sleep_lock && !d->locked);
	if ((fail == BUSY && d == &controller.dev) || (fail == BUSY_UP && d == &up.dev))
		return false;
	d->locked = true;
	return true;
}
static void device_unlock(struct device *d) { assert(d->locked); d->locked = false; }
static bool device_is_bound(struct device *d) { assert(d->locked); return d->driver != NULL; }
static struct i2c_adapter *i2c_get_adapter(int bus)
{
	assert(bus == 1 && controller.dev.locked);
	if (fail == ADAPTER) return NULL;
	++adapters;
	return &adapter;
}
static void i2c_put_adapter(struct i2c_adapter *a)
{
	assert(controller.dev.locked && !registered && a == &adapter);
	--adapters;
}
static bool i2c_check_functionality(struct i2c_adapter *a, int f)
{
	return f == I2C_FUNC_I2C && fail != FUNCTION;
}
static struct i2c_client *i2c_verify_client(struct device *d)
{
	return d == &adapter.dev ? NULL : (struct i2c_client *)d;
}
static int device_for_each_child(struct device *d, void *arg, int (*fn)(struct device *, void *))
{
	int rc;
	assert(controller.dev.locked && adapters && d == &adapter.dev);
	++walks;
	rc = fn(&adapter.dev, arg); /* Non-client child. */
	if (!rc && !(registered && fail == LOST_SLIDER)) rc = fn(&base.dev, arg);
	if (!rc && fail != MISSING && !(walks == 3 && (fail == AFTER || fail == LOST_UP)) &&
	    !(walks == 4 && fail == AFTER_CLOCK))
		rc = fn(&up.dev, arg);
	if (!rc && fail == DUPLICATE) rc = fn(&base.dev, arg);
	if (!rc && (fail == OTHER || fail == HAS_NFC)) rc = fn(&extra.dev, arg);
	if (!rc && registered)
		rc = fn(fail == WRONG_CLIENT ? &extra.dev : &reservation.dev, arg);
	return rc;
}
static struct i2c_client *i2c_new_dummy_device(struct i2c_adapter *a, unsigned int addr)
{
	assert(a == &adapter && addr == 0x28 && walks == 1 && !registered);
	++attempts;
	if (fail == IN_USE) return (struct i2c_client *)(intptr_t)-EBUSY;
	++registered;
	return &reservation;
}
static void i2c_unregister_device(struct i2c_client *c)
{
	assert(c == &reservation && registered && !c->dev.locked && (walks == 2 || walks == 3));
	--registered;
	++releases;
}

#ifdef TEST_COMBINED
static int check_bb3(unsigned int ms);
#include "combined.c"
#else
#include "observe.c"
#endif

static void setup(enum failure fault)
{
	fail = fault;
	adapter.retries = fault == RETRIES;
	arm = true;
	completed = false;
	walks = attempts = releases = 0;
	node.compatible = fail == TYPE ? "other" : "qcom,geni-i2c";
	slider.compatible = "oneplus,ist8801-alert-slider";
	controller.dev.driver = fail == UNBOUND ? NULL : &host;
	adapter.dev.parent = fail == PARENT ? NULL : &controller.dev;
	adapter.dev.of_node = fail == WRONG_BUS ? &slider : &node;
	base = (struct i2c_client){.adapter=&adapter, .addr=0x18,
		.dev={.of_node=fail == MISSING_DT ? NULL : &slider,
		      .driver=fail == WRONG_DRIVER ? &dummy : &hall},
		.flags=fail == FLAG};
	up = (struct i2c_client){.adapter=&adapter, .addr=0x19,
		.dev={.driver=fail == UNBOUND_UP ? NULL : &dummy}};
	extra = (struct i2c_client){.adapter=&adapter, .addr=fail == OTHER ? 0x30 : 0x28,
		.dev={.driver=&dummy}};
	reservation = extra;
	if (fail == NOT_BOUND) reservation.dev.driver = NULL;
}

static void released(void)
{
	assert(!nodes && !platforms && !sleep_lock && !adapters && !registered);
	assert(!controller.dev.locked && !base.dev.locked && !up.dev.locked);
	assert(!extra.dev.locked && !reservation.dev.locked);
}

#ifndef TEST_COMBINED
static void exercise(enum failure fault)
{
	setup(fault);
	assert((observe_init() == 0) == (fail == NONE));
	assert(completed == (fail == NONE));
	assert(attempts == (fail == NONE || fail >= IN_USE));
	assert(releases == (fail == NONE || fail > IN_USE));
	if (releases) assert(walks == 3);
	released();
	if (completed) observe_exit();
}

#else
/* Model the clock provider while the real reservation code owns 0x28. */
static int votes;
static int check_bb3(unsigned int ms)
{
	assert(ms == 500);
	assert(!votes++ && registered && walks == 2 && controller.dev.locked);
	assert(sleep_lock == 1 && !adapter.retries && !base.dev.locked &&
	       !up.dev.locked && !reservation.dev.locked);
	if (fail == CLOCK_BUSY) return -EBUSY;
	if (fail == CLOCK_TIMEOUT) return -ETIMEDOUT;
	if (fail == RETRIES_CHANGED) adapter.retries = 1;
	if (fail == CLIENT_CHANGED) reservation.dev.driver = NULL;
	return 0;
}

static void combined(enum failure fault)
{
	int ret;

	setup(fault);
	votes = 0;
	ret = combined_init();
	assert(completed == (fault == NONE));
	assert((ret == 0) == (fault == NONE));
	if (fault == CLOCK_TIMEOUT) assert(ret == -ETIMEDOUT);
	if (fault == CLOCK_BUSY) assert(ret == -EBUSY);
	assert(votes == (fault == NONE || fault == AFTER || fault > RETRIES));
	assert(attempts == (fault == NONE || fault >= IN_USE));
	assert(releases == (fault == NONE || fault > IN_USE));
	if (releases) assert(walks == (fault >= NOT_BOUND && fault <= WRONG_CLIENT ? 3 : 4));
	released();
	if (completed) combined_exit();
}
#endif

int main(void)
{
	assert(result_ops.set("1", NULL) == -EPERM);
#ifdef TEST_COMBINED
	assert(!arm && combined_init() == -EPERM && !attempts && !votes);
	for (int i = NONE; i < COMBINED_END; ++i)
		if (i != END) combined(i);
	printf("%d combined reservation cases passed\n", COMBINED_END - 1);
#else
	assert(!arm && observe_init() == -EPERM && !attempts);
	for (int i = NONE; i < END; ++i) exercise(i);
	printf("Unarmed refusal and %d observer cases passed\n", END);
#endif
	return 0;
}
