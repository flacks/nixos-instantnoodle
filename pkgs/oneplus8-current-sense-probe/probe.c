// SPDX-License-Identifier: GPL-2.0-only
// Copyright 2026 Jean Lucas <jean@4ray.co>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/init.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include "transaction.h"

static bool arm;
module_param(arm, bool, 0400);
MODULE_PARM_DESC(arm, "Explicitly arm one unplugged ADC-channel coupling probe");
static bool restoration_pending;
module_param(restoration_pending, bool, 0400);

struct sense_context {
	struct regmap *map;
	ktime_t deadline;
};

static int sense_read(void *context, unsigned int address, unsigned int *value)
{
	struct sense_context *c = context;

	if (address != SENSE_ADC && address != SENSE_USB &&
	    address != SENSE_MAIN && address != SENSE_STATE)
		return -EPERM;
	return regmap_read(c->map, address, value);
}

static int sense_update(void *context, unsigned int address,
			unsigned int mask, unsigned int value)
{
	struct sense_context *c = context;

	if (address != SENSE_ADC || mask != SENSE_BIT || (value & ~SENSE_BIT))
		return -EPERM;
	return regmap_update_bits(c->map, address, mask, value);
}

static int sense_wait(void *context, unsigned int ms)
{
	struct sense_context *c = context;

	if (ktime_compare(ktime_get_boottime(), c->deadline) >= 0)
		return -ETIMEDOUT;
	if (ms)
		msleep(ms);
	return ktime_compare(ktime_get_boottime(), c->deadline) >= 0 ? -ETIMEDOUT : 0;
}

static void sense_phase(void *context, const char *name, unsigned int value)
{
	(void)context;
	pr_info("oneplus8_current_sense: phase=%s adc=0x%02x\n", name, value);
}

static const struct sense_ops sense_io = {
	.read = sense_read, .update = sense_update,
	.wait = sense_wait, .phase = sense_phase,
};

static int __init current_sense_init(void)
{
	struct sense_result result;
	struct sense_context c;
	struct device *dev;
	struct module *owner = NULL;
	int rc;

	if (!arm)
		return -EACCES;
	dev = bus_find_device_by_name(&platform_bus_type, NULL,
		"c440000.spmi:pmic@2:charger@1000");
	if (!dev)
		return -ENODEV;
	if (!device_trylock(dev)) {
		rc = -EBUSY;
		goto put_device;
	}
	if (!dev->parent || strcmp(dev_name(dev->parent), "0-02") ||
	    !device_is_compatible(dev, "qcom,pm8150b-charger") ||
	    !dev->driver || strcmp(dev->driver->name, "qcom-smbx-charger")) {
		rc = -ENODEV;
		goto unlock_device;
	}
	owner = dev->driver->owner;
	if (owner && !try_module_get(owner)) {
		rc = -ENODEV;
		goto unlock_device;
	}
	c.map = dev_get_regmap(dev->parent, NULL);
	if (!c.map) {
		rc = -ENODEV;
		goto put_owner;
	}
	c.deadline = ktime_add_ms(ktime_get_boottime(), 30000);
	rc = sense_run(&sense_io, &c, &result);
	pr_info("oneplus8_current_sense: outcome=%d owned=%u restored=%u forward=%u inverse=%u\n",
		rc, result.owned, result.restored, result.forward_writes, result.inverse_writes);
	if (result.owned) {
		/* Never discard code/device ownership after an uncertain inverse. */
		restoration_pending = true;
		__module_get(THIS_MODULE);
		device_unlock(dev);
		pr_crit("oneplus8_current_sense: restoration unverified; retained ownership; keep USB unplugged\n");
		return 0;
	}
put_owner:
	if (owner)
		module_put(owner);
unlock_device:
	device_unlock(dev);
put_device:
	put_device(dev);
	return rc;
}

static void __exit current_sense_exit(void)
{
	/* Successful initialization already restored hardware and released refs. */
}

module_init(current_sense_init);
module_exit(current_sense_exit);
MODULE_AUTHOR("Jean Lucas <jean@4ray.co>");
MODULE_DESCRIPTION("Bounded development-only PM8150B current-channel coupling probe");
MODULE_LICENSE("GPL");
