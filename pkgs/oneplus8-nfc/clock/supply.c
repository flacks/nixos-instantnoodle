// SPDX-License-Identifier: GPL-2.0
/* One L12A consumer around an active-only BB3 request. No controller I/O. */
#include "bb3.h"
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>

#define BANK_PATH "/soc@0/rsc@18200000/regulators-0"
enum node_index { DWC3, FEMTO, BANK, L12A, S5A, NUM_NODES };

static const char *const paths[NUM_NODES] = {
	[DWC3] = "/soc@0/usb@a600000",
	[FEMTO] = "/soc@0/phy@88e3000",
	[BANK] = BANK_PATH,
	[L12A] = BANK_PATH "/ldo12",
	[S5A] = BANK_PATH "/smps5",
};

static bool arm, completed, release_failed;
module_param(arm, bool, 0400);
MODULE_PARM_DESC(arm, "Allow one independent L12A request around 500 ms of BB3");

static int reject_result(const char *value, const struct kernel_param *kp)
{
	return -EPERM;
}

static const struct kernel_param_ops result_ops = {
	.set = reject_result,
	.get = param_get_bool,
};
module_param_cb(completed, &result_ops, &completed, 0400);
MODULE_PARM_DESC(completed, "Both requests completed and released");
module_param_cb(release_failed, &result_ops, &release_failed, 0400);
MODULE_PARM_DESC(release_failed, "Ambiguous regulator release. Stop and reboot normally");

static bool references(struct device_node *node, const char *key,
		       int bytes, struct device_node *expected)
{
	struct device_node *ref;
	bool match;
	int len;

	if (!of_find_property(node, key, &len) || len != bytes)
		return false;
	ref = of_parse_phandle(node, key, 0);
	match = ref == expected;
	of_node_put(ref);
	return match;
}

static bool string_is(struct device_node *node, const char *key, const char *value)
{
	const char *s;

	return !of_property_read_string(node, key, &s) && !strcmp(s, value);
}

static bool rail(struct device_node *node, const char *name, u32 min_uv, u32 max_uv)
{
	u32 value;

	return string_is(node, "regulator-name", name) &&
	       !of_property_read_u32(node, "regulator-min-microvolt", &value) &&
	       value == min_uv &&
	       !of_property_read_u32(node, "regulator-max-microvolt", &value) &&
	       value == max_uv;
}

static bool topology(struct device_node **nodes)
{
	u32 cells;

	return string_is(nodes[BANK], "qcom,pmic-id", "a") &&
	       string_is(nodes[DWC3], "phy-names", "usb2-phy") &&
	       !of_property_read_u32(nodes[FEMTO], "#phy-cells", &cells) && !cells &&
	       references(nodes[DWC3], "phys", 12, nodes[FEMTO]) &&
	       references(nodes[FEMTO], "vdda18-supply", 4, nodes[L12A]) &&
	       references(nodes[BANK], "vdd-l7-l12-l14-l15-supply", 4, nodes[S5A]) &&
	       rail(nodes[L12A], "vreg_l12a_1p8", 1800000, 1800000) &&
	       !of_find_property(nodes[L12A], "regulator-always-on", NULL) &&
	       !of_find_property(nodes[L12A], "regulator-boot-on", NULL) &&
	       !of_find_property(nodes[L12A], "regulator-coupled-with", NULL) &&
	       rail(nodes[S5A], "vreg_s5a_1p9", 1824000, 2040000) &&
	       of_find_property(nodes[S5A], "regulator-always-on", NULL);
}

static struct device *claim(struct device_node *node, const char *compat,
			    const char *driver)
{
	struct platform_device *pdev;
	struct device *dev;

	if (!of_device_is_compatible(node, compat))
		return NULL;
	pdev = of_find_device_by_node(node);
	if (!pdev)
		return NULL;
	dev = &pdev->dev;
	if (device_trylock(dev)) {
		if (device_is_bound(dev) && dev->driver &&
		    !strcmp(dev->driver->name, driver))
			return dev;
		device_unlock(dev);
	}
	put_device(dev);
	return NULL;
}

static void release(struct device *dev)
{
	device_unlock(dev);
	put_device(dev);
}

static bool powered(struct regulator *ldo)
{
	return regulator_is_enabled(ldo) == 1 &&
	       regulator_get_voltage(ldo) == 1800000;
}

/* Only retained for diagnosis after an ambiguous regulator_disable(). */
static struct device *consumer;
static struct regulator *supply;

static int check_supply(struct device_node *phy)
{
	int ret;

	/* Use the PHY's verified phandle but never share its consumer link. */
	consumer = root_device_register("op8-nfc-supply");
	if (IS_ERR(consumer))
		return PTR_ERR(consumer);
	supply = of_regulator_get_optional(consumer, phy, "vdda18");
	if (IS_ERR(supply)) {
		ret = PTR_ERR(supply);
		goto unregister;
	}
	ret = -EAGAIN;
	if (!powered(supply))
		goto put;
	ret = regulator_enable(supply);
	if (ret)
		goto put;
	ret = powered(supply) ? check_bb3(500) : -EIO;
	if (!powered(supply))
		ret = -EIO;
	if (regulator_disable(supply)) {
		/*
		 * The core can report failure either side of decrementing the
		 * count. Never retry or put a possibly live handle. Keep the
		 * consumer and block unload until an ordinary restart.
		 */
		__module_get(THIS_MODULE);
		release_failed = true;
		return 0;
	}
	if (!powered(supply))
		ret = -EIO;
put:
	regulator_put(supply);
unregister:
	root_device_unregister(consumer);
	return ret;
}

static int check_devices(struct device_node **nodes)
{
	struct device *usb, *phy, *bank;
	int ret = -ENODEV;

	usb = claim(nodes[DWC3], "qcom,sm8250-dwc3", "dwc3-qcom");
	if (!usb)
		return ret;
	/* Keep the existing USB user active. Never resume a sleeping port. */
	if (pm_runtime_get_if_active(usb) != 1) {
		ret = -EAGAIN;
		goto unlock;
	}
	phy = claim(nodes[FEMTO], "qcom,sm8250-usb-hs-phy",
		    "qcom-snps-hs-femto-v2-phy");
	if (!phy)
		goto idle;
	bank = claim(nodes[BANK], "qcom,pm8150-rpmh-regulators", "qcom-rpmh-regulator");
	if (bank) {
		ret = check_supply(nodes[FEMTO]);
		release(bank);
	}
	release(phy);
idle:
	pm_runtime_put(usb);
unlock:
	release(usb);
	return ret;
}

static int __init supply_init(void)
{
	struct device_node *nodes[NUM_NODES] = {};
	unsigned int flags;
	int i, ret = -ENODEV;

	if (!arm)
		return -EPERM;
	if (!of_machine_is_compatible("oneplus,instantnoodle") ||
	    cmd_db_read_addr("ldoa12") != 0x42300 ||
	    cmd_db_read_slave_id("ldoa12") != CMD_DB_HW_VRM ||
	    cmd_db_read_addr("smpa5") != 0x40100 ||
	    cmd_db_read_slave_id("smpa5") != CMD_DB_HW_VRM)
		return -ENODEV;

	flags = lock_system_sleep();
	for (i = 0; i < NUM_NODES; i++) {
		nodes[i] = of_find_node_by_path(paths[i]);
		if (!nodes[i] || !of_device_is_available(nodes[i]))
			goto out;
	}
	if (topology(nodes))
		ret = check_devices(nodes);
out:
	for (i = NUM_NODES - 1; i >= 0; i--)
		of_node_put(nodes[i]);
	unlock_system_sleep(flags);
	completed = !ret && !release_failed;
	return ret;
}

static void __exit supply_exit(void)
{
	/* A failed release pins this module. Only the clean path unloads. */
}

module_init(supply_init);
module_exit(supply_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 8 independent NFC clock supply diagnostic");
