// SPDX-License-Identifier: GPL-2.0
/* Exercise supply.c with a fake board and independent USB and test votes. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define OP8_BB3_H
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
#define IS_ERR_OR_NULL(p) (!(p) || IS_ERR(p))
#define PTR_ERR(p) ((intptr_t)(p))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
typedef uint32_t u32;

struct kernel_param { int unused; };
struct kernel_param_ops {
	int (*set)(const char *, const struct kernel_param *);
	int (*get)(char *, const struct kernel_param *);
};
static int param_get_bool(char *buf, const struct kernel_param *kp) { return 0; }

struct device_node { const char *path, *compatible; int refs; };
struct device_driver { const char *name; };
struct device {
	struct device_node *of_node;
	struct device_driver *driver;
	bool locked, held;
};
struct platform_device { struct device dev; };
struct regulator { bool held, voted; };
struct property { int length; };
enum cmd_db_hw_type { CMD_DB_HW_ARC = 3, CMD_DB_HW_VRM = 4 };

enum location { PMIC, PHY, DWC, L12, S5, NODE_COUNT };
static struct device_node tree[] = {
	[PMIC] = { "/soc@0/rsc@18200000/regulators-0", "qcom,pm8150-rpmh-regulators", 0 },
	[PHY] = { "/soc@0/phy@88e3000", "qcom,sm8250-usb-hs-phy", 0 },
	[DWC] = { "/soc@0/usb@a600000", "qcom,sm8250-dwc3", 0 },
	[L12] = { "/soc@0/rsc@18200000/regulators-0/ldo12", NULL, 0 },
	[S5] = { "/soc@0/rsc@18200000/regulators-0/smps5", NULL, 0 },
};
static struct platform_device devices[NODE_COUNT];
static struct device_driver drivers[] = {
	[PMIC] = { "qcom-rpmh-regulator" },
	[PHY] = { "qcom-snps-hs-femto-v2-phy" },
	[DWC] = { "dwc3-qcom" },
};
static struct device_driver wrong = { "other" };
static struct device root;
static struct regulator ldo;
static bool sleep_lock, pm_hold, pinned;
static unsigned int enables, disables, clocks;
static int owner;
#define THIS_MODULE (&owner)

enum fault {
	GOOD, BOARD, ADDRESS, SLAVE, PM_OFF, PM_ERROR, ROOT_ERROR, LOOKUP_ERROR,
	ENABLE_ERROR, CLOCK_ERROR, DISABLE_EARLY, DISABLE_LATE,
	NO_NODE, DISABLED, WRONG_TYPE, NO_DEVICE, BUSY, UNBOUND, NO_DRIVER,
	WRONG_DRIVER, MISSING_LINK, WRONG_LINK, LONG_LINK, DANGLING_LINK,
	NO_NAME, BAD_NAME, NO_CELLS, BAD_CELLS, NO_MIN, NO_MAX, BAD_MIN, BAD_MAX,
	ALWAYS_ON, BOOT_ON, COUPLED, NO_PARENT_HOLD,
	NOT_ENABLED, ENABLED_ERROR, LOW_VOLTAGE, VOLTAGE_ERROR
};
static enum fault fail;
static int target;
static bool fault_at(enum fault f, struct device_node *n)
{
	return fail == f && n == &tree[target];
}

static unsigned int lock_system_sleep(void)
{
	assert(!sleep_lock);
	sleep_lock = true;
	return 42;
}
static void unlock_system_sleep(unsigned int flags)
{
	assert(sleep_lock && flags == 42 && !pm_hold);
	sleep_lock = false;
}
static bool of_machine_is_compatible(const char *s)
{
	assert(!strcmp(s, "oneplus,instantnoodle"));
	return fail != BOARD;
}
static struct device_node *of_find_node_by_path(const char *path)
{
	for (int i = 0; i < NODE_COUNT; ++i) {
		if (strcmp(path, tree[i].path)) continue;
		if (fault_at(NO_NODE, &tree[i])) return NULL;
		++tree[i].refs;
		return &tree[i];
	}
	assert(false);
	return NULL;
}
static void of_node_put(struct device_node *n)
{
	if (!n) return;
	assert(n->refs > 0);
	--n->refs;
}
static bool of_device_is_available(struct device_node *n)
{
	assert(n && n->refs);
	return !fault_at(DISABLED, n);
}
static bool of_device_is_compatible(struct device_node *n, const char *s)
{
	assert(n && n->refs && n->compatible);
	assert(!strcmp(n->compatible, s));
	return !fault_at(WRONG_TYPE, n);
}
static enum location link_target(struct device_node *n, const char *name)
{
	assert(n->refs);
	if (n == &tree[DWC] && !strcmp(name, "phys")) return PHY;
	if (n == &tree[PHY] && !strcmp(name, "vdda18-supply")) return L12;
	assert(n == &tree[PMIC] && !strcmp(name, "vdd-l7-l12-l14-l15-supply"));
	return S5;
}
static struct property *of_find_property(struct device_node *n, const char *key, int *len)
{
	static struct property present;

	assert(n->refs);
	if (n == &tree[L12]) {
		if (!strcmp(key, "regulator-always-on")) return fail == ALWAYS_ON ? &present : NULL;
		if (!strcmp(key, "regulator-boot-on")) return fail == BOOT_ON ? &present : NULL;
		assert(!strcmp(key, "regulator-coupled-with"));
		return fail == COUPLED ? &present : NULL;
	}
	if (n == &tree[S5]) {
		assert(!strcmp(key, "regulator-always-on"));
		return fail == NO_PARENT_HOLD ? NULL : &present;
	}
	if (fault_at(MISSING_LINK, n)) return NULL;
	*len = link_target(n, key) == PHY ? 12 : 4;
	if (fault_at(LONG_LINK, n)) *len += 4;
	return &present;
}
static struct device_node *of_parse_phandle(struct device_node *n, const char *key, int index)
{
	struct device_node *ref = &tree[link_target(n, key)];

	assert(index == 0);
	if (fault_at(DANGLING_LINK, n)) return NULL;
	if (fault_at(WRONG_LINK, n)) ref = &tree[DWC];
	++ref->refs;
	return ref;
}
static int of_property_read_string(struct device_node *n, const char *key, const char **val)
{
	assert(n->refs);
	if (fault_at(NO_NAME, n)) return -EINVAL;
	if (n == &tree[DWC]) {
		assert(!strcmp(key, "phy-names"));
		*val = "usb2-phy";
	} else if (n == &tree[PMIC]) {
		assert(!strcmp(key, "qcom,pmic-id"));
		*val = "a";
	} else {
		assert(n == &tree[L12] || n == &tree[S5]);
		assert(!strcmp(key, "regulator-name"));
		*val = n == &tree[L12] ? "vreg_l12a_1p8" : "vreg_s5a_1p9";
	}
	if (fault_at(BAD_NAME, n)) *val = "wrong";
	return 0;
}
static int of_property_read_u32(struct device_node *n, const char *key, u32 *val)
{
	bool min = !strcmp(key, "regulator-min-microvolt");

	if (n == &tree[PHY]) {
		assert(n->refs && !strcmp(key, "#phy-cells"));
		if (fault_at(NO_CELLS, n)) return -EINVAL;
		*val = fault_at(BAD_CELLS, n);
		return 0;
	}
	assert(n->refs && (n == &tree[L12] || n == &tree[S5]));
	assert(min || !strcmp(key, "regulator-max-microvolt"));
	if (fault_at(min ? NO_MIN : NO_MAX, n)) return -EINVAL;
	*val = n == &tree[L12] ? 1800000 : (min ? 1824000 : 2040000);
	if (fault_at(min ? BAD_MIN : BAD_MAX, n)) ++*val;
	return 0;
}
static bool resource_fault(enum fault f, const char *id)
{
	bool child = !strcmp(id, "ldoa12");

	assert(child || !strcmp(id, "smpa5"));
	return fail == f && target == (child ? L12 : S5);
}
static u32 cmd_db_read_addr(const char *id)
{
	if (resource_fault(ADDRESS, id)) return 0x40000;
	return !strcmp(id, "ldoa12") ? 0x42300 : 0x40100;
}
static enum cmd_db_hw_type cmd_db_read_slave_id(const char *id)
{
	return resource_fault(SLAVE, id) ? CMD_DB_HW_ARC : CMD_DB_HW_VRM;
}

static struct platform_device *of_find_device_by_node(struct device_node *n)
{
	int i = n - tree;
	struct device *d = &devices[i].dev;

	assert(sleep_lock && n->refs && i <= DWC && !d->held);
	if (fault_at(NO_DEVICE, n)) return NULL;
	d->of_node = n;
	d->driver = &drivers[i];
	if (fault_at(WRONG_DRIVER, n)) d->driver = &wrong;
	if (fault_at(NO_DRIVER, n)) d->driver = NULL;
	d->held = true;
	return &devices[i];
}
static void put_device(struct device *d)
{
	assert(d->held && !d->locked && sleep_lock);
	d->held = false;
}
static bool device_trylock(struct device *d)
{
	assert(sleep_lock && d->held && !d->locked);
	if (fault_at(BUSY, d->of_node)) return false;
	d->locked = true;
	return true;
}
static bool device_is_bound(struct device *d)
{
	assert(d->locked);
	return !fault_at(UNBOUND, d->of_node);
}
static void device_unlock(struct device *d)
{
	assert(sleep_lock && d->locked && (!root.held || pinned));
	if (d == &devices[DWC].dev) assert(!pm_hold);
	d->locked = false;
}
static int pm_runtime_get_if_active(struct device *d)
{
	assert(d == &devices[DWC].dev && d->locked && !pm_hold);
	if (fail == PM_OFF) return 0;
	if (fail == PM_ERROR) return -EINVAL;
	pm_hold = true;
	return 1;
}
static void pm_runtime_put(struct device *d)
{
	assert(d == &devices[DWC].dev && d->locked && pm_hold);
	assert(!devices[PHY].dev.locked && !devices[PMIC].dev.locked);
	pm_hold = false;
}

static void held(void)
{
	assert(sleep_lock && pm_hold && devices[DWC].dev.locked);
	assert(devices[PHY].dev.locked && devices[PMIC].dev.locked);
}
static struct device *root_device_register(const char *name)
{
	held();
	assert(!root.held && !strcmp(name, "op8-nfc-supply"));
	if (fail == ROOT_ERROR) return ERR_PTR(-ENOMEM);
	root.held = true;
	return &root;
}
static void root_device_unregister(struct device *d)
{
	held();
	assert(d == &root && root.held && !ldo.held && !pinned);
	root.held = false;
}
static struct regulator *of_regulator_get_optional(struct device *d,
					    struct device_node *n, const char *id)
{
	held();
	assert(d == &root && d->held && !ldo.held);
	assert(n == &tree[PHY] && n->refs && !strcmp(id, "vdda18"));
	if (fail == LOOKUP_ERROR) return ERR_PTR(-ENODEV);
	ldo.held = true;
	return &ldo;
}
static void regulator_put(struct regulator *r)
{
	held();
	assert(r == &ldo && r->held && !r->voted && !pinned && root.held);
	assert(fail != DISABLE_EARLY && fail != DISABLE_LATE);
	r->held = false;
}
static int samples;
static int regulator_is_enabled(struct regulator *r)
{
	held();
	assert(r == &ldo && r->held && root.held);
	++samples;
	assert(samples <= 4 && r->voted == (samples == 2 || samples == 3));
	if (samples == target && fail == NOT_ENABLED) return 0;
	if (samples == target && fail == ENABLED_ERROR) return -EIO;
	return 1;
}
static int regulator_get_voltage(struct regulator *r)
{
	held();
	assert(r == &ldo && r->held && root.held);
	if (samples == target && fail == LOW_VOLTAGE) return 1799999;
	if (samples == target && fail == VOLTAGE_ERROR) return -EIO;
	return 1800000;
}
static int regulator_enable(struct regulator *r)
{
	held();
	assert(r == &ldo && r->held && !r->voted && !enables && samples == 1);
	++enables;
	if (fail == ENABLE_ERROR) return -ETIMEDOUT;
	r->voted = true;
	return 0;
}
static int check_bb3(unsigned int ms)
{
	held();
	assert(ms == 500 && root.held && ldo.held && ldo.voted && !clocks);
	assert(samples == 2 && enables == 1 && !disables);
	++clocks;
	return fail == CLOCK_ERROR ? -EBUSY : 0;
}
static int regulator_disable(struct regulator *r)
{
	held();
	assert(r == &ldo && r->held && r->voted && !disables);
	++disables;
	/* The same errno may occur before or after the reference is lost. */
	if (fail == DISABLE_EARLY) return -EIO;
	r->voted = false;
	return fail == DISABLE_LATE ? -EIO : 0;
}
static void __module_get(int *module)
{
	held();
	assert(module == THIS_MODULE && !pinned && disables == 1);
	assert(root.held && ldo.held);
	pinned = true;
}

#include "supply.c"

static int cases;
static void exercise(enum fault fault, int which)
{
	bool ambiguous = fault == DISABLE_EARLY || fault == DISABLE_LATE;
	bool sample_fault = fault >= NOT_ENABLED;
	bool clock = fault == GOOD || fault == CLOCK_ERROR || ambiguous ||
		     (sample_fault && which >= 3);
	int ret;

	fail = fault;
	target = which;
	/* Each trial represents a fresh boot, including after a pinned module. */
	root.held = ldo.held = ldo.voted = pinned = false;
	completed = release_failed = false;
	arm = true;
	enables = disables = clocks = samples = 0;

	ret = supply_init();
	assert((fault == GOOD || ambiguous) ? ret == 0 : ret < 0);
	assert(completed == (fault == GOOD) && release_failed == ambiguous);
	assert(clocks == clock);
	assert(disables == (clock || (sample_fault && which == 2)));
	assert(enables == (disables || fault == ENABLE_ERROR));
	assert(pinned == ambiguous && root.held == ambiguous && ldo.held == ambiguous);
	assert(ldo.voted == (fault == DISABLE_EARLY));
	if (ambiguous) {
		assert(consumer == &root && supply == &ldo);
	} else if (!ret) {
		assert(samples == 4);
		supply_exit();
	}
	assert(!pm_hold && !sleep_lock);
	for (int i = 0; i < NODE_COUNT; ++i) {
		assert(!tree[i].refs);
		assert(!devices[i].dev.held && !devices[i].dev.locked);
	}
	++cases;
}

int main(void)
{
	assert(!arm && !completed && !release_failed);
	assert(result_ops.set("1", NULL) == -EPERM && !completed && !release_failed);
	assert(supply_init() == -EPERM && !sleep_lock && !enables && !clocks);
	for (int f = GOOD; f <= DISABLE_LATE; ++f) {
		if (f == ADDRESS || f == SLAVE) continue;
		exercise(f, 0);
	}
	for (int i = 0; i < NODE_COUNT; ++i) {
		exercise(NO_NODE, i);
		exercise(DISABLED, i);
		if (i <= DWC)
			for (int f = WRONG_TYPE; f <= DANGLING_LINK; ++f)
				exercise(f, i);
		if (i == PHY) {
			exercise(NO_CELLS, i);
			exercise(BAD_CELLS, i);
		}
		if (i == PMIC || i == DWC || i == L12 || i == S5) {
			exercise(NO_NAME, i);
			exercise(BAD_NAME, i);
		}
		if (i == L12 || i == S5) {
			exercise(ADDRESS, i);
			exercise(SLAVE, i);
			for (int f = NO_MIN; f <= BAD_MAX; ++f)
				exercise(f, i);
		}
	}
	for (int f = ALWAYS_ON; f <= NO_PARENT_HOLD; ++f) exercise(f, 0);
	for (int f = NOT_ENABLED; f <= VOLTAGE_ERROR; ++f)
		for (int sample = 1; sample <= 4; ++sample)
			exercise(f, sample);
	printf("Unarmed refusal and %d simulated supply cases passed\n", cases);
	return 0;
}
