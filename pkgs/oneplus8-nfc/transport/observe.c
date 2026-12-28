// SPDX-License-Identifier: GPL-2.0
/* A one-shot address reservation. No transfer ops, GPIO requests or IRQs. */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/string.h>
#include <linux/suspend.h>

#define BUS_PATH "/soc@0/geniqup@9c0000/i2c@984000"
#define NFC_ADDR 0x28

static bool arm;
module_param(arm, bool, 0400);
MODULE_PARM_DESC(arm, "Allow a single address reservation on the checked bus");

/* Output only. Unlike module parameters, users cannot set this on insertion. */
static bool completed;

static int reject_result(const char *value, const struct kernel_param *kp)
{
	return -EPERM;
}

static const struct kernel_param_ops result_ops = {
	.set = reject_result,
	.get = param_get_bool,
};
module_param_cb(completed, &result_ops, &completed, 0400);
MODULE_PARM_DESC(completed, "Reservation released and slider clients rechecked");

struct owners {
	struct i2c_adapter *adapter;
	struct i2c_client *reservation;
	unsigned int seen;
};

static bool bound_to(struct device *dev, const char *name)
{
	return device_is_bound(dev) && dev->driver && !strcmp(dev->driver->name, name);
}

static int check_client(struct device *dev, void *data)
{
	struct owners *owners = data;
	struct i2c_client *client = i2c_verify_client(dev);
	unsigned int bit;
	u32 up;
	int ret = -EBUSY;

	/* Ignore non-client children like the i2c-dev character device. */
	if (!client)
		return 0;
	if (!device_trylock(dev))
		return -EBUSY;
	if (client->adapter != owners->adapter || client->flags)
		goto out;

	switch (client->addr) {
	case 0x18:
		if (!bound_to(dev, "oneplus8-alert-slider") ||
		    !dev->of_node ||
		    !of_device_is_compatible(dev->of_node, "oneplus,ist8801-alert-slider") ||
		    of_property_read_u32(dev->of_node, "oneplus,up-address", &up) ||
		    up != 0x19)
			goto out;
		bit = 1;
		break;
	case 0x19:
		if (!bound_to(dev, "dummy") || dev->of_node)
			goto out;
		bit = 2;
		break;
	case NFC_ADDR:
		if (client != owners->reservation || !bound_to(dev, "dummy") ||
		    dev->of_node)
			goto out;
		bit = 4;
		break;
	default:
		goto out;
	}
	if (!(owners->seen & bit)) {
		owners->seen |= bit;
		ret = 0;
	}
out:
	device_unlock(dev);
	return ret;
}

static int check_bus(struct i2c_adapter *adapter, struct i2c_client *reservation)
{
	struct owners owners = { .adapter = adapter, .reservation = reservation };
	int ret = device_for_each_child(&adapter->dev, &owners, check_client);

	if (ret)
		return ret;
	return owners.seen == (reservation ? 7 : 3) ? 0 : -ENODEV;
}

static int reserve_once(struct i2c_adapter *adapter)
{
	struct i2c_client *client;
	int after, ret;

	ret = check_bus(adapter, NULL);
	if (ret)
		return ret;
	client = i2c_new_dummy_device(adapter, NFC_ADDR);
	if (IS_ERR(client))
		return PTR_ERR(client);
	ret = check_bus(adapter, client);
	i2c_unregister_device(client);
	after = check_bus(adapter, NULL);
	return ret ? ret : after;
}

static int __init observe_init(void)
{
	struct device_node *node;
	struct platform_device *controller;
	struct i2c_adapter *adapter;
	unsigned int flags;
	int ret = -ENODEV;

	if (!arm)
		return -EPERM;
	if (!of_machine_is_compatible("oneplus,instantnoodle"))
		return -ENODEV;

	node = of_find_node_by_path(BUS_PATH);
	if (!node)
		return -ENODEV;
	if (!of_device_is_available(node) ||
	    !of_device_is_compatible(node, "qcom,geni-i2c") ||
	    of_property_present(node, "clock-frequency") ||
	    of_property_present(node, "qcom,clk-freq-out"))
		goto put_node;
	controller = of_find_device_by_node(node);
	if (!controller)
		goto put_node;

	/* Hold the platform driver stable BEFORE taking the adapter reference.
	 * Adapter teardown waits for references while holding this same lock.
	 */
	flags = lock_system_sleep();
	if (!device_trylock(&controller->dev)) {
		ret = -EBUSY;
		goto unlock_sleep;
	}
	if (!bound_to(&controller->dev, "geni_i2c"))
		goto unlock_controller;
	adapter = i2c_get_adapter(1);
	if (!adapter)
		goto unlock_controller;
	if (adapter->dev.parent == &controller->dev &&
	    adapter->dev.of_node == node &&
	    i2c_check_functionality(adapter, I2C_FUNC_I2C))
		ret = reserve_once(adapter);
	i2c_put_adapter(adapter);
unlock_controller:
	device_unlock(&controller->dev);
unlock_sleep:
	unlock_system_sleep(flags);
	put_device(&controller->dev);
put_node:
	of_node_put(node);
	completed = !ret;
	return ret;
}

static void __exit observe_exit(void)
{
	/* Every resource was released before module_init returned. */
}

module_init(observe_init);
module_exit(observe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 8 NFC address reservation without controller I/O");
