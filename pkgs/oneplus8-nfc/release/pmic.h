// SPDX-License-Identifier: GPL-2.0
#ifndef OP8_NFC_RELEASE_PMIC_H
#define OP8_NFC_RELEASE_PMIC_H

#ifdef __KERNEL__
#include <linux/array_size.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/ktime.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/spmi.h>
#include <linux/string.h>
#endif

/*
 * Zero-initialize once. Open and close in the same sleepable task with
 * system sleep excluded. The map belongs to the bound PMIC driver.
 */
struct op8_pmic {
	struct device *arb;
	struct spmi_device *sid0;
	struct regmap *map;
};

static void op8_pmic_close(struct op8_pmic *pmic)
{
	pmic->map = NULL;
	if (pmic->sid0) {
		device_unlock(&pmic->sid0->dev);
		spmi_device_put(pmic->sid0);
		pmic->sid0 = NULL;
	}
	if (pmic->arb) {
		device_unlock(pmic->arb);
		put_device(pmic->arb);
		pmic->arb = NULL;
	}
}

static bool op8_pmic_property(struct device_node *node, const char *key,
			      const void *expected, int bytes)
{
	int len;
	const void *data = of_get_property(node, key, &len);

	return data && len == bytes && !memcmp(data, expected, bytes);
}

static int op8_pmic_lock(struct device *dev, struct device_node *node,
			 const char *driver)
{
	if (!device_trylock(dev))
		return -EBUSY;
	/* A supplier may drop its mutex while unbinding its consumers. */
	if (dev->of_node == node && device_is_bound(dev) &&
	    dev->links.status == DL_DEV_DRIVER_BOUND && dev->driver &&
	    !strcmp(dev->driver->name, driver))
		return 0;
	device_unlock(dev);
	return -ENODEV;
}

/* Never treat a late but matching read as proof of a timely transition. */
static int op8_pmic_read(struct op8_pmic *pmic, unsigned int addr,
			 unsigned int *value, ktime_t deadline)
{
	int ret;

	if (!ktime_before(ktime_get(), deadline))
		return -ETIMEDOUT;
	ret = regmap_read(pmic->map, addr, value);
	if (ret)
		return ret;
	if (!ktime_before(ktime_get(), deadline))
		return -ETIMEDOUT;
	return *value <= 0xff ? 0 : -EIO;
}

static int op8_pmic_identify(struct op8_pmic *pmic)
{
	/* Confirm the PM8150, all three LN blocks and the adjacent RF block. */
	static const struct {
		unsigned int addr, expected;
	} identity[] = {
		{ 0x0104, 0x51 }, { 0x0105, 0x1e },
		{ 0x5104, 0x06 }, { 0x5105, 0x08 },
		{ 0x5204, 0x06 }, { 0x5205, 0x08 },
		{ 0x5304, 0x06 }, { 0x5305, 0x08 },
		{ 0x5404, 0x06 }, { 0x5405, 0x09 },
		{ 0x5301, 0x05 },
	};
	ktime_t deadline = ktime_add_ms(ktime_get(), 20);
	unsigned int i, value;
	int ret;

	for (i = 0; i < ARRAY_SIZE(identity); i++) {
		ret = op8_pmic_read(pmic, identity[i].addr, &value, deadline);
		if (ret)
			return ret;
		if (value != identity[i].expected)
			return -ENODEV;
	}
	/* Only verified BB3 revision 5 reaches this pin-control register. */
	ret = op8_pmic_read(pmic, 0x534a, &value, deadline);
	if (ret)
		return ret;
	return value & 1 ? -EBUSY : 0;
}

static int op8_pmic_wait(struct op8_pmic *pmic, bool active, bool idle_check)
{
	ktime_t deadline = ktime_add_ms(ktime_get(), 20);
	unsigned int enable, settled, matches = 0;
	int ret;

	if (!pmic->map)
		return -ENODEV;
	for (;;) {
		ret = op8_pmic_read(pmic, 0x5346, &enable, deadline);
		if (ret)
			return ret;
		ret = op8_pmic_read(pmic, 0x5308, &settled, deadline);
		if (ret)
			return ret;
		if ((enable >> 7) == active && (settled >> 7) == active) {
			if (++matches == 2)
				return 0;
		} else {
			/* Reject a busy baseline, even if the other user leaves. */
			if (idle_check)
				return -EBUSY;
			matches = 0;
		}
		usleep_range(100, 200);
	}
}

static int op8_pmic_confirm(struct op8_pmic *pmic, bool active)
{
	return op8_pmic_wait(pmic, active, false);
}

static int op8_pmic_open(struct op8_pmic *pmic)
{
	static const char board[] = "oneplus,instantnoodle\0qcom,kona\0qcom,sm8250";
	static const char arbiter[] = "qcom,spmi-pmic-arb";
	static const char primary[] = "qcom,pm8150\0qcom,spmi-pmic";
	static const unsigned char reg[8] = {}; /* SID 0, SPMI_USID */
	struct device_node *root, *bus, *node;
	struct platform_device *pdev;
	struct spmi_device *sdev;
	struct regmap *map;
	int ret = -ENODEV;

	if (pmic->arb || pmic->sid0 || pmic->map)
		return -EBUSY;
	root = of_find_node_by_path("/");
	bus = of_find_node_by_path("/soc@0/spmi@c440000");
	node = of_find_node_by_path("/soc@0/spmi@c440000/pmic@0");
	if (!root || !bus || !node || !of_device_is_available(bus) ||
	    !of_device_is_available(node) ||
	    !op8_pmic_property(root, "compatible", board, sizeof(board)) ||
	    !op8_pmic_property(bus, "compatible", arbiter, sizeof(arbiter)) ||
	    !op8_pmic_property(node, "compatible", primary, sizeof(primary)) ||
	    !op8_pmic_property(node, "reg", reg, sizeof(reg)))
		goto out;

	/* Parent first. Neither a device reference nor a map pins devres. */
	pdev = of_find_device_by_node(bus);
	if (!pdev)
		goto out;
	ret = op8_pmic_lock(&pdev->dev, bus, "spmi_pmic_arb");
	if (ret) {
		put_device(&pdev->dev);
		goto out;
	}
	pmic->arb = &pdev->dev;
	ret = -ENODEV;
	sdev = spmi_find_device_by_of_node(node);
	if (!sdev)
		goto out;
	ret = op8_pmic_lock(&sdev->dev, node, "pmic-spmi");
	if (ret) {
		spmi_device_put(sdev);
		goto out;
	}
	pmic->sid0 = sdev;
	ret = -ENODEV;
	if (sdev->usid || !sdev->ctrl || sdev->ctrl->nr ||
	    sdev->dev.parent != &sdev->ctrl->dev ||
	    sdev->ctrl->dev.parent != pmic->arb || sdev->ctrl->dev.of_node != bus)
		goto out;

	map = dev_get_regmap(&sdev->dev, NULL);
	if (IS_ERR_OR_NULL(map) || regmap_get_device(map) != &sdev->dev ||
	    regmap_get_val_bytes(map) != 1 || regmap_get_reg_stride(map) != 1 ||
	    regmap_get_max_register(map) != 0xffff)
		goto out;
	pmic->map = map;
	ret = op8_pmic_identify(pmic);
	if (!ret)
		ret = op8_pmic_wait(pmic, false, true);
out:
	if (ret)
		op8_pmic_close(pmic);
	of_node_put(node);
	of_node_put(bus);
	of_node_put(root);
	return ret;
}

#endif
