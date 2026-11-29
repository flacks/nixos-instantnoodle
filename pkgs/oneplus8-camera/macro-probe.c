// SPDX-License-Identifier: GPL-2.0-only
/* Identify the OnePlus 8 Shine GC2375 without programming a sensor mode. */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

static int gc2375_read_id(struct i2c_client *client)
{
	u8 reg = 0xf0;
	u8 id[2];
	struct i2c_msg msgs[] = {
		{ .addr = client->addr, .len = 1, .buf = &reg },
		{ .addr = client->addr, .flags = I2C_M_RD, .len = sizeof(id), .buf = id },
	};
	int ret;

	ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret != ARRAY_SIZE(msgs))
		return dev_err_probe(&client->dev, ret < 0 ? ret : -EIO, "ID read failed\n");

	dev_info(&client->dev, "Sensor ID 0x%02x%02x (expected 0x2375)\n", id[0], id[1]);
	return id[0] == 0x23 && id[1] == 0x75 ? 0 : -ENODEV;
}

static int gc2375_probe(struct i2c_client *client)
{
	enum { VIO, BOB };
	struct regulator_bulk_data supplies[] = {
		[VIO] = { .supply = "vio", .init_load_uA = 100000 },
		[BOB] = { .supply = "bob", .init_load_uA = 800000 },
	};
	struct device *dev = &client->dev;
	struct gpio_desc *reset, *vana;
	struct device_node *node;
	struct clk *clock;
	int ret, cleanup;

	if (!of_machine_is_compatible("oneplus,instantnoodle") || client->addr != 0x17)
		return -ENODEV;
	node = of_find_node_by_path("/soc@0/cci@ac4f000/i2c-bus@1/camera@17");
	if (!node)
		return -ENODEV;
	ret = node == dev->of_node ? 0 : -ENODEV;
	of_node_put(node);
	if (ret)
		return ret;
	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;

	clock = devm_clk_get(dev, NULL);
	if (IS_ERR(clock))
		return dev_err_probe(dev, PTR_ERR(clock), "Missing MCLK1\n");
	if (clk_get_rate(clock) != 24000000)
		return dev_err_probe(dev, -EINVAL, "Expected 24 MHz MCLK1\n");

	vana = devm_gpiod_get(dev, "vana", GPIOD_OUT_LOW);
	if (IS_ERR(vana))
		return dev_err_probe(dev, PTR_ERR(vana), "Missing VANA gate\n");
	ret = regulator_bulk_get(dev, ARRAY_SIZE(supplies), supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Missing macro supplies\n");

	/* The stock module drives this line high before VIO and low after MCLK. */
	reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(reset)) {
		ret = dev_err_probe(dev, PTR_ERR(reset), "Missing reset\n");
		goto free_supplies;
	}
	usleep_range(2000, 2500);
	ret = regulator_enable(supplies[VIO].consumer);
	if (ret)
		goto reset_low;
	usleep_range(1000, 1500);
	ret = regulator_enable(supplies[BOB].consumer);
	if (ret)
		goto disable_vio;
	gpiod_set_value_cansleep(vana, 1);
	usleep_range(1000, 1500);
	ret = clk_prepare_enable(clock);
	if (ret)
		goto disable_bob;
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(reset, 0);
	usleep_range(1000, 1500);

	ret = gc2375_read_id(client);

	gpiod_set_value_cansleep(reset, 1);
	usleep_range(1000, 1500);
	clk_disable_unprepare(clock);
	usleep_range(1000, 1500);
disable_bob:
	cleanup = regulator_disable(supplies[BOB].consumer);
	if (cleanup)
		ret = dev_err_probe(dev, cleanup, "Cannot release BOB\n");
	gpiod_set_value_cansleep(vana, 0);
disable_vio:
	cleanup = regulator_disable(supplies[VIO].consumer);
	if (cleanup)
		ret = dev_err_probe(dev, cleanup, "Cannot release VIO\n");
	usleep_range(2000, 2500);
reset_low:
	gpiod_set_value_cansleep(reset, 0);
	usleep_range(1000, 1500);
free_supplies:
	regulator_bulk_free(ARRAY_SIZE(supplies), supplies);
	if (!ret)
		dev_info(dev, "Probe finished; clock, analog gate and power votes released\n");
	return ret;
}

static const struct of_device_id gc2375_probe_match[] = {
	{ .compatible = "oneplus,instantnoodle-gc2375-probe" },
	{}
};
MODULE_DEVICE_TABLE(of, gc2375_probe_match);

static struct i2c_driver gc2375_driver = {
	.driver = { .name = "oneplus8-gc2375-probe", .of_match_table = gc2375_probe_match },
	.probe = gc2375_probe,
};
module_i2c_driver(gc2375_driver);

MODULE_DESCRIPTION("OnePlus 8 Shine GC2375 macro identification probe");
MODULE_LICENSE("GPL");
