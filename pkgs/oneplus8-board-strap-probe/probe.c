// SPDX-License-Identifier: GPL-2.0
/* Bounded development diagnostic, never a production driver or service. */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/machine.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/pinmux.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/string.h>

#include "gpio-layout.h"
#include "transaction.h"

static bool sample;
module_param(sample, bool, 0);
MODULE_PARM_DESC(sample, "Read both OEM straps three times; default only claims and validates");

struct board_pin {
	unsigned int sid;
	unsigned int gpio;
};

struct board_context {
	struct pmic_gpio_state *state;
	struct pmic_gpio_pad *pad;
};

static const struct board_pin pins[] = { { 4, 2 }, { 2, 1 } };
static const u8 config_offsets[] = { 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x4a };
static const u8 expected_config[] = { 0, 0, 5, 0, 0, 1, 0x80, 0 };

static int board_read(void *context, unsigned int offset, unsigned char *value)
{
	struct board_context *pin = context;
	unsigned int data;
	int ret;

	ret = regmap_read(pin->state->map, pin->pad->base + offset, &data);
	if (!ret)
		*value = data;
	return ret;
}

static int board_write(void *context, unsigned int offset, unsigned char value)
{
	struct board_context *pin = context;

	/* This diagnostic must never write direction, output or enable registers. */
	if (offset != 0x41 && offset != 0x42)
		return -EINVAL;
	return regmap_write(pin->state->map, pin->pad->base + offset, value);
}

static void board_wait(void *context)
{
	/* OEM waits timer-frequency * 5000 / 1000000 ticks. */
	usleep_range(5000, 5100);
}

static int board_config(struct board_context *pin, u8 *config)
{
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(config_offsets); i++) {
		ret = board_read(pin, config_offsets[i], &config[i]);
		if (ret)
			return ret;
	}
	return 0;
}

static int board_probe_pin(const struct board_pin *input)
{
	struct board_strap_result result;
	struct pmic_gpio_state *state;
	struct pmic_gpio_pad saved_pad;
	struct board_strap_io io;
	struct board_context context;
	const struct pinmux_ops *ops;
	struct gpio_desc *gpio;
	struct pin_desc *desc;
	struct device *dev;
	u8 before[ARRAY_SIZE(config_offsets)], after[ARRAY_SIZE(config_offsets)];
	u8 value;
	u32 base;
	unsigned int i;
	char name[64];
	int ret;

	snprintf(name, sizeof(name), "c440000.spmi:pmic@%x:gpio@c000", input->sid);
	dev = bus_find_device_by_name(&platform_bus_type, NULL, name);
	if (!dev)
		return -ENODEV;
	if (!device_trylock(dev)) {
		ret = -EBUSY;
		goto put_device;
	}
	/* The qualified production driver is built in; retain its device lock. */
	if (!dev->driver || strcmp(dev->driver->name, "qcom-spmi-gpio") ||
	    dev->driver->owner || of_get_child_count(dev->of_node)) {
		ret = -ENODEV;
		goto unlock_device;
	}
	ret = device_property_read_u32(dev, "reg", &base);
	if (ret)
		goto unlock_device;
	state = dev_get_drvdata(dev);
	if (!state || base != 0xc000 || state->dev != dev ||
	    state->map != dev_get_regmap(dev->parent, NULL) ||
	    !state->ctrl || state->ctrl->dev != dev ||
	    state->ctrl->driver_data != state || state->usid != input->sid ||
	    state->pid_base != 0xc0 || state->chip.parent != dev ||
	    state->chip.ngpio != 12 || state->ctrl->desc->npins != 12 ||
	    state->chip.set_config) {
		ret = -EINVAL;
		goto unlock_device;
	}
	ops = state->ctrl->desc->pmxops;
	if (!ops || ops->request || ops->free || ops->gpio_request_enable ||
	    ops->gpio_disable_free || gpiochip_line_is_irq(&state->chip, input->gpio)) {
		ret = -EBUSY;
		goto unlock_device;
	}
	context.state = state;
	context.pad = state->ctrl->desc->pins[input->gpio].drv_data;
	if (!context.pad || context.pad->base != base + input->gpio * 0x100 ||
	    !context.pad->input_enabled || context.pad->output_enabled ||
	    !context.pad->is_enabled || !context.pad->lv_mv_type ||
	    context.pad->power_source || context.pad->pullup != 5 ||
	    context.pad->function || context.pad->analog_pass || context.pad->dtest_buffer) {
		ret = -EINVAL;
		goto unlock_device;
	}
	ret = board_read(&context, 0x04, &value);
	if (ret || value != 0x10) {
		ret = ret ? ret : -EINVAL;
		goto unlock_device;
	}
	ret = board_read(&context, 0x05, &value);
	if (ret || value != 0x10) {
		ret = ret ? ret : -EINVAL;
		goto unlock_device;
	}
	ret = board_read(&context, 0x15, &value);
	if (ret || value) {
		ret = ret ? ret : -EBUSY;
		goto unlock_device;
	}
	ret = board_config(&context, before);
	if (ret || memcmp(before, expected_config, sizeof(before))) {
		ret = ret ? ret : -EBUSY;
		goto unlock_device;
	}
	memcpy(&saved_pad, context.pad, sizeof(saved_pad));
	/* ASIS: no direction/config callback; request/free hooks are absent above. */
	gpio = gpiochip_request_own_desc(&state->chip, input->gpio,
					 "oneplus8-board-strap", 0, GPIOD_ASIS);
	if (IS_ERR(gpio)) {
		ret = PTR_ERR(gpio);
		goto unlock_device;
	}
	if (!mutex_trylock(&state->ctrl->mutex)) {
		ret = -EBUSY;
		goto free_gpio;
	}
	desc = radix_tree_lookup(&state->ctrl->pin_desc_tree, input->gpio);
	if (!desc || desc->drv_data != context.pad || !mutex_trylock(&desc->mux_lock)) {
		ret = -EBUSY;
		goto unlock_controller;
	}
	/* Hold this lock so a new mux owner cannot slip past the GPIO claim. */
	if (!desc->gpio_owner || desc->mux_owner || desc->mux_usecount ||
	    desc->mux_setting || gpiochip_line_is_irq(&state->chip, input->gpio)) {
		ret = -EBUSY;
		goto unlock_pin;
	}
	ret = board_config(&context, after);
	if (ret || memcmp(before, after, sizeof(before)) ||
	    memcmp(&saved_pad, context.pad, sizeof(saved_pad))) {
		ret = ret ? ret : -EIO;
		goto unlock_pin;
	}
	io = (struct board_strap_io) {
		.context = &context, .read = board_read, .write = board_write,
		.wait = board_wait,
	};
	for (i = 0; sample && i < 3; i++) {
		ret = board_strap_sample(&io, &result);
		pr_info("oneplus8_board_strap: sid=%u gpio=%u index=%u status=%u bit=%u ret=%d restore=%d\n",
			input->sid, input->gpio, i, result.status,
			result.status & 1, ret, result.restore_error);
		if (ret)
			break;
	}
	if (!ret)
		ret = board_config(&context, after);
	if (!ret && (memcmp(before, after, sizeof(before)) ||
		     memcmp(&saved_pad, context.pad, sizeof(saved_pad))))
		ret = -EIO;
unlock_pin:
	mutex_unlock(&desc->mux_lock);
unlock_controller:
	mutex_unlock(&state->ctrl->mutex);
free_gpio:
	gpiochip_free_own_desc(gpio);
	if (!ret)
		ret = board_config(&context, after);
	if (!ret && (memcmp(before, after, sizeof(before)) ||
		     memcmp(&saved_pad, context.pad, sizeof(saved_pad))))
		ret = -EIO;
	pr_info("oneplus8_board_strap: validated sid=%u gpio=%u sample=%u ret=%d\n",
		input->sid, input->gpio, sample, ret);
unlock_device:
	device_unlock(dev);
put_device:
	put_device(dev);
	return ret;
}

static int __init board_strap_init(void)
{
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(pins); i++) {
		ret = board_probe_pin(&pins[i]);
		if (ret) {
			pr_err("oneplus8_board_strap: stopped input=%u ret=%d\n", i, ret);
			return ret;
		}
	}
	pr_info("oneplus8_board_strap: complete sample=%u inputs=%zu\n",
		sample, ARRAY_SIZE(pins));
	return 0;
}

static void __exit board_strap_exit(void)
{
	/* No retained device reference, GPIO claim or register modification. */
}

module_init(board_strap_init);
module_exit(board_strap_exit);
MODULE_DESCRIPTION("Exact-kernel OnePlus 8 OEM board strap diagnostic");
MODULE_LICENSE("GPL");
