// SPDX-License-Identifier: GPL-2.0-only
/* Manually loaded wiring fixture, never a production autoloaded module.
 * The generic driver remains separate; this creates only the verified OnePlus 8
 * client with a low drive ceiling (12 versus stock 54) for initial observation.
 * There is no IRQ, calibration, FF upload or motor command in this fixture.
 */
#include <linux/device.h>
#include <linux/gpio/machine.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/property.h>
#include <linux/slab.h>

static struct i2c_client *client;
static const struct property_entry properties[] = {
	PROPERTY_ENTRY_U32("awinic,resonance-frequency-hz", 170),
	PROPERTY_ENTRY_U32("awinic,drive-level", 12),
	PROPERTY_ENTRY_U32("awinic,overdrive-level", 12),
	{ }
};
static const struct software_node node = { .properties = properties };
GPIO_LOOKUP_SINGLE(reset_lookup, NULL, "f100000.pinctrl", 72, "reset", GPIO_ACTIVE_LOW);

static int __init canary_init(void)
{
	struct device_node *bus, *panel;
	struct i2c_adapter *adapter;
	struct i2c_board_info info = {
		I2C_BOARD_INFO("aw8697-haptics", 0x5a),
		.swnode = &node,
	};
	int error;

	if (!of_machine_is_compatible("oneplus,instantnoodle"))
		return -ENODEV;
	panel = of_find_node_by_path("/regulator-panel-avdd");
	if (!panel)
		return -ENODEV;
	error = of_property_present(panel, "gpio") || of_property_present(panel, "gpios") ||
		of_property_present(panel, "pinctrl-0") ? -EINVAL : 0;
	of_node_put(panel);
	if (error)
		return error;
	bus = of_find_node_by_path("/soc@0/geniqup@ac0000/i2c@a8c000");
	if (!bus)
		return -ENODEV;
	adapter = of_device_is_available(bus) ? of_get_i2c_adapter_by_node(bus) : NULL;
	of_node_put(bus);
	if (!adapter)
		return -ENODEV;
	reset_lookup.dev_id = kasprintf(GFP_KERNEL, "%d-005a", adapter->nr);
	if (!reset_lookup.dev_id) {
		i2c_put_adapter(adapter);
		return -ENOMEM;
	}
	gpiod_add_lookup_table(&reset_lookup);
	client = i2c_new_client_device(adapter, &info);
	i2c_put_adapter(adapter);
	if (IS_ERR(client)) {
		error = PTR_ERR(client);
		goto remove_lookup;
	}
	if (!client->dev.driver || strcmp(client->dev.driver->name, "aw8697-haptics")) {
		error = -ENODEV;
		i2c_unregister_device(client);
		goto remove_lookup;
	}
	return 0;
remove_lookup:
	gpiod_remove_lookup_table(&reset_lookup);
	kfree(reset_lookup.dev_id);
	return error;
}

static void __exit canary_exit(void)
{
	/* Client teardown closes input and holds reset before its lookup is freed. */
	i2c_unregister_device(client);
	gpiod_remove_lookup_table(&reset_lookup);
	kfree(reset_lookup.dev_id);
}
module_init(canary_init);
module_exit(canary_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Manual OnePlus 8 AW8697 low-drive wiring fixture");
