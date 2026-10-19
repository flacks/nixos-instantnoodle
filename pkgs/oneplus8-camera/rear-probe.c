// SPDX-License-Identifier: GPL-2.0-only
/*
 * OnePlus 8 IMX586 identification probe.
 *
 * Follow the Semco module's stock power sequence, read the sensor ID, then
 * release every power vote. No sensor configuration, streaming, actuator,
 * EEPROM or calibration writes are performed. This is a development probe,
 * not the eventual generic V4L2 sensor driver.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/limits.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

enum rear_supply {
	REAR_VANA,
	REAR_BOB,
	REAR_VAF,
	REAR_VDIG,
	REAR_VDIG2,
	REAR_VIO,
	REAR_NUM_SUPPLIES,
};

static const struct {
	const char *name;
	int min_uv;
	int max_uv;
	int load_ua;
} rear_supplies[] = {
	[REAR_VANA] = { "vana", 2040000, 2040000, 300000 },
	[REAR_BOB] = { "bob", 3008000, 3960000, 250000 },
	[REAR_VAF] = { "vaf", 2800000, 3000000, 600000 },
	[REAR_VDIG] = { "vdig", 1104000, 1104000, 1200000 },
	[REAR_VDIG2] = { "vdig2", 1104000, 1104000, 600000 },
	[REAR_VIO] = { "vio", 1800000, 1800000, 0 },
};

struct rear_probe {
	struct regulator *supplies[REAR_NUM_SUPPLIES];
	struct gpio_desc *reset;
	struct gpio_desc *vana;
	struct gpio_desc *vana2;
	struct clk *clock;
	unsigned long enabled;
	unsigned long voted;
	bool clock_enabled;
};

static int rear_enable(struct rear_probe *probe, enum rear_supply id)
{
	struct regulator *supply = probe->supplies[id];
	int ret;

	ret = regulator_set_voltage(supply, rear_supplies[id].min_uv,
				    rear_supplies[id].max_uv);
	if (ret)
		return ret;
	probe->voted |= BIT(id);

	ret = regulator_set_load(supply, rear_supplies[id].load_ua);
	if (ret < 0)
		return ret;

	ret = regulator_enable(supply);
	if (!ret)
		probe->enabled |= BIT(id);

	return ret;
}

static int rear_disable(struct i2c_client *client, struct rear_probe *probe,
			enum rear_supply id)
{
	struct regulator *supply = probe->supplies[id];
	int ret, error = 0;

	if (probe->enabled & BIT(id)) {
		ret = regulator_disable(supply);
		if (ret) {
			dev_err(&client->dev, "%s disable failed: %d\n",
				rear_supplies[id].name, ret);
			error = ret;
		}
	}
	if (probe->voted & BIT(id)) {
		ret = regulator_set_load(supply, 0);
		if (ret < 0) {
			dev_err(&client->dev, "%s load release failed: %d\n",
				rear_supplies[id].name, ret);
			error = ret;
		}
		ret = regulator_set_voltage(supply, 0, INT_MAX);
		if (ret) {
			dev_err(&client->dev, "%s voltage release failed: %d\n",
				rear_supplies[id].name, ret);
			error = ret;
		}
	}
	return error;
}

static int rear_power_down(struct i2c_client *client, struct rear_probe *probe)
{
	static const enum rear_supply order[] = {
		REAR_VIO, REAR_VDIG, REAR_VDIG2, REAR_VAF, REAR_VANA, REAR_BOB,
	};
	int i, ret, error = 0;

	gpiod_set_value_cansleep(probe->reset, 1);
	usleep_range(1000, 1500);
	if (probe->clock_enabled)
		clk_disable_unprepare(probe->clock);
	usleep_range(1000, 1500);

	for (i = 0; i < ARRAY_SIZE(order); i++) {
		if (order[i] == REAR_VANA)
			gpiod_set_value_cansleep(probe->vana, 0);
		if (order[i] == REAR_BOB)
			gpiod_set_value_cansleep(probe->vana2, 0);
		ret = rear_disable(client, probe, order[i]);
		if (ret)
			error = ret;
	}
	return error;
}

static int rear_power_up(struct rear_probe *probe)
{
	int ret;

	ret = rear_enable(probe, REAR_VANA);
	if (ret)
		return ret;
	gpiod_set_value_cansleep(probe->vana, 1);
	usleep_range(1000, 1500);

	ret = rear_enable(probe, REAR_BOB);
	if (ret)
		return ret;
	gpiod_set_value_cansleep(probe->vana2, 1);

	ret = rear_enable(probe, REAR_VAF);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	ret = rear_enable(probe, REAR_VDIG);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	ret = rear_enable(probe, REAR_VDIG2);
	if (ret)
		return ret;
	ret = rear_enable(probe, REAR_VIO);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	ret = clk_prepare_enable(probe->clock);
	if (ret)
		return ret;
	probe->clock_enabled = true;
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(probe->reset, 0);
	usleep_range(1000, 1500);

	return 0;
}

static int rear_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct rear_probe probe = {};
	u8 address[] = { 0x00, 0x16 };
	u8 value[2];
	struct i2c_msg messages[] = {
		{ .addr = client->addr, .len = sizeof(address), .buf = address },
		{ .addr = client->addr, .flags = I2C_M_RD,
		  .len = sizeof(value), .buf = value },
	};
	unsigned int id;
	int i, ret, cleanup;

	if (!of_machine_is_compatible("oneplus,instantnoodle") ||
	    client->addr != 0x1a)
		return -ENODEV;
	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;

	probe.clock = devm_clk_get(dev, NULL);
	if (IS_ERR(probe.clock))
		return dev_err_probe(dev, PTR_ERR(probe.clock), "Missing clock\n");
	if (clk_get_rate(probe.clock) != 19200000)
		return dev_err_probe(dev, -EINVAL, "Expected 19.2 MHz clock\n");
	for (i = 0; i < REAR_NUM_SUPPLIES; i++) {
		probe.supplies[i] = devm_regulator_get(dev, rear_supplies[i].name);
		if (IS_ERR(probe.supplies[i]))
			return dev_err_probe(dev, PTR_ERR(probe.supplies[i]),
					     "Missing %s supply\n", rear_supplies[i].name);
	}
	probe.reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(probe.reset))
		return dev_err_probe(dev, PTR_ERR(probe.reset), "Missing reset\n");
	probe.vana = devm_gpiod_get(dev, "vana", GPIOD_OUT_LOW);
	if (IS_ERR(probe.vana))
		return dev_err_probe(dev, PTR_ERR(probe.vana), "Missing VANA gate\n");
	probe.vana2 = devm_gpiod_get(dev, "vana2", GPIOD_OUT_LOW);
	if (IS_ERR(probe.vana2))
		return dev_err_probe(dev, PTR_ERR(probe.vana2), "Missing VANA2 gate\n");

	ret = rear_power_up(&probe);
	if (ret) {
		dev_err(dev, "Power sequence failed: %d\n", ret);
		goto power_down;
	}
	ret = i2c_transfer(client->adapter, messages, ARRAY_SIZE(messages));
	if (ret != ARRAY_SIZE(messages)) {
		ret = ret < 0 ? ret : -EIO;
		dev_err(dev, "Sensor ID read failed: %d\n", ret);
		goto power_down;
	}
	id = (value[0] << 8) | value[1];
	ret = id == 0x0586 ? 0 : -ENODEV;
	dev_info(dev, "Sensor ID 0x%04x (expected 0x0586)\n", id);

power_down:
	cleanup = rear_power_down(client, &probe);
	if (!cleanup)
		dev_info(dev, "Probe finished; reset asserted and power votes released\n");
	return ret ?: cleanup;
}

static const struct of_device_id rear_of_match[] = {
	{ .compatible = "oneplus,instantnoodle-imx586-probe" },
	{ }
};
MODULE_DEVICE_TABLE(of, rear_of_match);

static struct i2c_driver rear_driver = {
	.driver = {
		.name = "oneplus8-imx586-probe",
		.of_match_table = rear_of_match,
	},
	.probe = rear_probe,
};
module_i2c_driver(rear_driver);

MODULE_DESCRIPTION("OnePlus 8 IMX586 bounded identification probe");
MODULE_LICENSE("GPL");
