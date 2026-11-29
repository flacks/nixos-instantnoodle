// SPDX-License-Identifier: GPL-2.0-only
/* Ofilm IMX481 on the OnePlus 8. Identify the module and release its power. */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

enum supply { BOB, VDIG, VIO };

static int imx481_read_id(struct i2c_client *client)
{
	u8 reg[] = { 0x00, 0x16 };
	u8 id[2];
	struct i2c_msg msgs[] = {
		{ .addr = client->addr, .len = sizeof(reg), .buf = reg },
		{ .addr = client->addr, .flags = I2C_M_RD, .len = sizeof(id), .buf = id },
	};
	int ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));

	if (ret != ARRAY_SIZE(msgs))
		return dev_err_probe(&client->dev, ret < 0 ? ret : -EIO, "ID read failed\n");

	dev_info(&client->dev, "Sensor ID 0x%02x%02x (expected 0x0481)\n", id[0], id[1]);
	return id[0] == 0x04 && id[1] == 0x81 ? 0 : -ENODEV;
}

static int imx481_probe(struct i2c_client *client)
{
	struct regulator_bulk_data supplies[] = {
		[BOB]  = { .supply = "bob", .init_load_uA = 250000 },
		[VDIG] = { .supply = "vdig", .init_load_uA = 600000 },
		[VIO]  = { .supply = "vio" },
	};
	struct device *dev = &client->dev;
	struct gpio_desc *reset, *vana, *vaf;
	struct device_node *node;
	struct clk *clock;
	int i, enabled = 0, ret, cleanup;

	/* The IMX586 on CCI0 has the same I2C address and ID register. */
	node = of_find_node_by_path("/soc@0/cci@ac50000/i2c-bus@1/camera@1a");
	if (!node)
		return -ENODEV;
	ret = node == dev->of_node && client->addr == 0x1a &&
	      of_machine_is_compatible("oneplus,instantnoodle") ? 0 : -ENODEV;
	of_node_put(node);
	if (ret)
		return ret;
	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;

	clock = devm_clk_get(dev, NULL);
	if (IS_ERR(clock))
		return dev_err_probe(dev, PTR_ERR(clock), "Missing MCLK3\n");
	if (clk_get_rate(clock) != 19200000)
		return dev_err_probe(dev, -EINVAL, "Expected 19.2 MHz clock\n");

	reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(reset))
		return dev_err_probe(dev, PTR_ERR(reset), "Missing reset\n");
	vana = devm_gpiod_get(dev, "vana", GPIOD_OUT_LOW);
	if (IS_ERR(vana))
		return dev_err_probe(dev, PTR_ERR(vana), "Missing VANA gate\n");
	vaf = devm_gpiod_get(dev, "vaf", GPIOD_OUT_LOW);
	if (IS_ERR(vaf))
		return dev_err_probe(dev, PTR_ERR(vaf), "Missing VAF gate\n");

	ret = regulator_bulk_get(dev, ARRAY_SIZE(supplies), supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Missing ultrawide supplies\n");

	/* The diagnostic DT checks the board's existing voltage constraints. */
	for (i = 0; i < ARRAY_SIZE(supplies); i++) {
		ret = regulator_enable(supplies[i].consumer);
		if (ret) {
			dev_err(dev, "Cannot enable %s: %d\n", supplies[i].supply, ret);
			goto power_down;
		}
		enabled++;
		if (i == BOB) {
			gpiod_set_value_cansleep(vana, 1);
			usleep_range(1000, 1500);
			gpiod_set_value_cansleep(vaf, 1);
		}
		usleep_range(1000, 1500);
	}

	ret = clk_prepare_enable(clock);
	if (ret)
		goto power_down;
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(reset, 0);
	usleep_range(1000, 1500);
	ret = imx481_read_id(client);
	gpiod_set_value_cansleep(reset, 1);
	usleep_range(1000, 1500);
	clk_disable_unprepare(clock);
	usleep_range(1000, 1500);

power_down:
	gpiod_set_value_cansleep(vaf, 0);
	while (enabled) {
		i = --enabled;
		cleanup = regulator_disable(supplies[i].consumer);
		if (cleanup) {
			dev_err(dev, "Cannot release %s: %d\n", supplies[i].supply, cleanup);
			ret = cleanup;
		}
	}
	gpiod_set_value_cansleep(vana, 0);
	regulator_bulk_free(ARRAY_SIZE(supplies), supplies);
	if (!ret)
		dev_info(dev, "Probe finished; reset asserted and power votes released\n");
	return ret;
}

static const struct of_device_id imx481_probe_match[] = {
	{ .compatible = "oneplus,instantnoodle-imx481-probe" },
	{}
};
MODULE_DEVICE_TABLE(of, imx481_probe_match);

static struct i2c_driver imx481_driver = {
	.driver = { .name = "oneplus8-imx481-probe", .of_match_table = imx481_probe_match },
	.probe = imx481_probe,
};
module_i2c_driver(imx481_driver);

MODULE_DESCRIPTION("OnePlus 8 Ofilm IMX481 ultrawide identification probe");
MODULE_LICENSE("GPL");
