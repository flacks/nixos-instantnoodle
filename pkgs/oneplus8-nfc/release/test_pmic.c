// SPDX-License-Identifier: GPL-2.0
/* Exercise pmic.h with a virtual clock and a strictly read-only fake bus. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define IS_ERR_OR_NULL(p) (!(p) || (uintptr_t)(p) >= (uintptr_t)-4095)
typedef int64_t ktime_t;
static ktime_t now;
static bool oversleep;

static ktime_t ktime_get(void) { return now; }
static ktime_t ktime_add_ms(ktime_t t, unsigned int ms) { return t + ms * 1000; }
static bool ktime_before(ktime_t a, ktime_t b) { return a < b; }

enum { DL_DEV_DRIVER_BOUND, DL_DEV_UNBINDING };
struct device_node {
	const char *path;
	const void *compatible;
	int len, refs;
	bool missing, disabled;
};
struct device_driver { const char *name; };
struct device {
	struct device_node *of_node;
	struct device *parent;
	struct device_driver *driver;
	struct { int status; } links;
	bool locked, busy, unbound, missing;
	int refs;
};
struct platform_device { struct device dev; };
struct spmi_controller { struct device dev; int nr; };
struct spmi_device { struct device dev; struct spmi_controller *ctrl; int usid; };
struct regmap { struct device *dev; int width, stride, max; };

static struct device_node root, bus, node;
static struct platform_device arb;
static struct spmi_device chip;
static struct spmi_controller ctrl;
static struct device_driver arb_driver, chip_driver;
static struct regmap layout, *map;
static unsigned char reg[8];
static int reglen;

static struct device_node *of_find_node_by_path(const char *path)
{
	struct device_node *nodes[] = { &root, &bus, &node };

	for (unsigned int i = 0; i < ARRAY_SIZE(nodes); i++) {
		struct device_node *n = nodes[i];

		if (strcmp(path, n->path))
			continue;
		if (n->missing)
			return NULL;
		assert(n->refs == 0);
		n->refs++;
		return n;
	}
	assert(false);
}

static void of_node_put(struct device_node *n)
{
	if (n) {
		assert(n->refs == 1);
		n->refs--;
	}
}

static bool of_device_is_available(struct device_node *n)
{
	assert(n->refs);
	return !n->disabled;
}

static const void *of_get_property(const struct device_node *n,
				   const char *key, int *len)
{
	assert(n->refs);
	if (!strcmp(key, "compatible")) {
		*len = n->len;
		return n->compatible;
	}
	assert(n == &node && !strcmp(key, "reg"));
	*len = reglen;
	return reg;
}

static struct platform_device *of_find_device_by_node(struct device_node *n)
{
	assert(n == &bus && n->refs && !arb.dev.refs);
	if (arb.dev.missing)
		return NULL;
	arb.dev.refs++;
	return &arb;
}

static struct spmi_device *spmi_find_device_by_of_node(struct device_node *n)
{
	assert(n == &node && n->refs && arb.dev.locked && !chip.dev.refs);
	if (chip.dev.missing)
		return NULL;
	chip.dev.refs++;
	return &chip;
}

static bool device_trylock(struct device *dev)
{
	assert(dev->refs && !dev->locked);
	if (dev->busy)
		return false;
	dev->locked = true;
	return true;
}

static bool device_is_bound(struct device *dev)
{
	assert(dev->locked);
	return !dev->unbound;
}

static void device_unlock(struct device *dev)
{
	assert(dev->refs && dev->locked);
	if (dev == &arb.dev)
		assert(!chip.dev.refs);
	dev->locked = false;
}

static void put_device(struct device *dev)
{
	assert(dev->refs == 1 && !dev->locked);
	dev->refs--;
}

static void spmi_device_put(struct spmi_device *sdev)
{
	assert(sdev == &chip && arb.dev.locked);
	put_device(&sdev->dev);
}

static struct regmap *dev_get_regmap(struct device *dev, const char *name)
{
	assert(dev == &chip.dev && dev->locked && arb.dev.locked && !name);
	return map;
}
static struct device *regmap_get_device(struct regmap *m) { return m->dev; }
static int regmap_get_val_bytes(struct regmap *m) { return m->width; }
static int regmap_get_reg_stride(struct regmap *m) { return m->stride; }
static int regmap_get_max_register(struct regmap *m) { return m->max; }

static const unsigned int addresses[] = {
	0x104, 0x105, 0x5104, 0x5105, 0x5204, 0x5205,
	0x5304, 0x5305, 0x5404, 0x5405, 0x5301, 0x534a,
};
static const unsigned int values[] = { 81, 30, 6, 8, 6, 8, 6, 8, 6, 9, 5, 0xfe };
enum { ID_READS = ARRAY_SIZE(addresses), OPEN_READS = ID_READS + 4 };
static int reads, corrupt, error_at, slow_at, late_us;
static const char *pairs;
static unsigned int index_in_pairs;

static void usleep_range(unsigned long min, unsigned long max)
{
	assert(min == 100 && max == 200 && arb.dev.locked && chip.dev.locked);
	now += oversleep ? 20000 : max;
}

static int regmap_read(struct regmap *m, unsigned int addr, unsigned int *value)
{
	int i = reads++;

	assert(m == &layout && arb.dev.locked && chip.dev.locked);
	assert(arb.dev.refs && chip.dev.refs && i < 300);
	if (i < ID_READS) {
		assert(addr == addresses[i]);
		*value = values[i];
	} else {
		/* The last pair repeats. E and S set just one of the two flags. */
		char pair = pairs[index_in_pairs];
		bool enable = !(i & 1);

		assert(addr == (enable ? 0x5346 : 0x5308));
		assert(pair == '0' || pair == '1' || pair == 'E' || pair == 'S');
		*value = (pair == '1' || pair == (enable ? 'E' : 'S')) ? 0x80 : 0;
		*value |= i & 0x7f;
		if (!enable && pairs[index_in_pairs + 1])
			index_in_pairs++;
	}
	if (i == corrupt)
		*value ^= i < ID_READS ? 1 : 0x80;
	if (i == slow_at)
		now += late_us;
	return i == error_at ? -EACCES : 0;
}

#include "pmic.h"

static struct op8_pmic session;

static void reset(void)
{
#define NODE(path_, compat_) \
	(struct device_node){ .path = path_, .compatible = compat_, .len = sizeof(compat_) }
	root = NODE("/", "oneplus,instantnoodle\0qcom,kona\0qcom,sm8250");
	bus = NODE("/soc@0/spmi@c440000", "qcom,spmi-pmic-arb");
	node = NODE("/soc@0/spmi@c440000/pmic@0", "qcom,pm8150\0qcom,spmi-pmic");
#undef NODE
	arb_driver.name = "spmi_pmic_arb";
	chip_driver.name = "pmic-spmi";
	arb.dev = (struct device){ .of_node = &bus, .driver = &arb_driver };
	ctrl = (struct spmi_controller){ .dev = { .parent = &arb.dev, .of_node = &bus } };
	chip = (struct spmi_device){
		.dev = { .of_node = &node, .driver = &chip_driver, .parent = &ctrl.dev },
		.ctrl = &ctrl,
	};
	reglen = sizeof(reg);
	memset(reg, 0, sizeof(reg));
	layout = (struct regmap){ &chip.dev, 1, 1, 65535 };
	map = &layout;
	reads = index_in_pairs = 0;
	corrupt = error_at = slow_at = -1;
	late_us = 20000;
	now = 0;
	oversleep = false;
	pairs = "0";
}

static void clean(void)
{
	assert(!arb.dev.refs && !chip.dev.refs && !arb.dev.locked && !chip.dev.locked);
	assert(!root.refs && !bus.refs && !node.refs);
	assert(!session.arb && !session.sid0 && !session.map);
	assert(op8_pmic_confirm(&session, false) == -ENODEV);
	op8_pmic_close(&session);
}

static void rejected(int err, int count)
{
	assert(op8_pmic_open(&session) == err);
	assert(reads == count);
	clean();
}

static void open_idle(void)
{
	reset();
	assert(!op8_pmic_open(&session));
	assert(reads == OPEN_READS && !root.refs && !bus.refs && !node.refs);
	assert(arb.dev.locked && chip.dev.locked && session.map == map);
	assert(op8_pmic_open(&session) == -EBUSY);
	assert(arb.dev.locked && chip.dev.locked && reads == OPEN_READS);
}

static void test_binding(void)
{
	struct device_node *nodes[] = { &root, &bus, &node };
	struct device *devices[] = { &arb.dev, &chip.dev };
	struct device_driver bad = { "unexpected" };
	static const char other[64] = "unexpected";

#define BAD(assignment) do { reset(); assignment; rejected(-ENODEV, 0); } while (0)
	for (unsigned int i = 0; i < ARRAY_SIZE(nodes); i++) {
		struct device_node *n = nodes[i];

		BAD(n->missing = true);
		BAD(n->compatible = NULL);
		BAD(n->len--);
		BAD(n->compatible = other);
		if (n != &root)
			BAD(n->disabled = true);
	}
	BAD(reglen--);
	BAD(reglen++);
	BAD(reg[3] = 1);
	BAD(reg[7] = 1);
	for (unsigned int i = 0; i < ARRAY_SIZE(devices); i++) {
		struct device *dev = devices[i];

		BAD(dev->missing = true);
		BAD(dev->unbound = true);
		BAD(dev->driver = NULL);
		BAD(dev->driver = &bad);
		BAD(dev->of_node = &root);
		BAD(dev->links.status = DL_DEV_UNBINDING);
		reset();
		dev->busy = true;
		rejected(-EBUSY, 0);
	}
	BAD(ctrl.nr++);
	BAD(chip.usid++);
	BAD(chip.ctrl = NULL);
	BAD(chip.dev.parent = NULL);
	BAD(ctrl.dev.parent = NULL);
	BAD(ctrl.dev.of_node = &node);
	BAD(map = NULL);
	BAD(map = (void *)(intptr_t)-ENXIO);
	BAD(layout.dev = &arb.dev);
	BAD(layout.width++);
	BAD(layout.stride++);
	BAD(layout.max--);
#undef BAD
}

static void test_baseline(void)
{
	for (int i = 0; i < OPEN_READS; i++) {
		reset();
		error_at = i;
		rejected(-EACCES, i + 1);
		reset();
		corrupt = i;
		rejected(i < ID_READS - 1 ? -ENODEV : -EBUSY,
			 i < ID_READS ? i + 1 : (i | 1) + 1);
		reset();
		slow_at = i;
		rejected(-ETIMEDOUT, i + 1);
	}
}

static void confirm(const char *steps, bool active, int count)
{
	int before = reads;

	pairs = steps;
	index_in_pairs = 0;
	assert(op8_pmic_confirm(&session, active) == 0);
	assert(reads == before + 2 * count);
}

static void test_transitions(void)
{
	open_idle();
	confirm("0E1S11", true, 6);
	confirm("1", true, 2);
	confirm("1S0E00", false, 6);
	confirm("0", false, 2);
	op8_pmic_close(&session);
	clean();

	for (int active = 0; active <= 1; active++) {
		for (int i = 0; i < 4; i++) {
			open_idle();
			pairs = active ? "1" : "0";
			error_at = reads + i;
			assert(op8_pmic_confirm(&session, active) == -EACCES);
			assert(reads == error_at + 1);
			op8_pmic_close(&session);
			clean();
		}
		for (int delay = 19799; delay <= 19801; delay++) {
			open_idle();
			pairs = active ? "1" : "0";
			slow_at = reads + 3;
			late_us = delay;
			assert(op8_pmic_confirm(&session, active) ==
			       (delay < 19800 ? 0 : -ETIMEDOUT));
			op8_pmic_close(&session);
			clean();
		}
		open_idle();
		pairs = active ? "0" : "1";
		assert(op8_pmic_confirm(&session, active) == -ETIMEDOUT);
		assert(now == 20200 && reads == OPEN_READS + 200);
		op8_pmic_close(&session);
		clean();

		open_idle();
		oversleep = true;
		pairs = active ? "1" : "0";
		assert(op8_pmic_confirm(&session, active) == -ETIMEDOUT);
		assert(reads == OPEN_READS + 2);
		op8_pmic_close(&session);
		clean();
	}
}

int main(void)
{
	test_binding();
	test_baseline();
	test_transitions();
	puts("PM8150 binding, identity, idle, transition and timeout tests passed");
	return 0;
}
