// SPDX-License-Identifier: GPL-2.0-only
/* The OnePlus 8 alert slider uses a pair of IST8801 Hall sensors.
 * Publish the standard sound-profile axis consumed by feedbackd.
 */
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm.h>
#include <linux/regulator/consumer.h>
#include <linux/workqueue.h>
#include "core.h"

#ifndef ABS_SND_PROFILE
#define ABS_SND_PROFILE 0x22
#endif

#define IST8801_ID 0x81
#define IST8801_REG_OPF 0x08
#define IST8801_REG_DID 0x09
#define IST8801_REG_STATUS 0x10
#define IST8801_OPF_10HZ 0x10
#define SLIDER_VDD_MIN_UV 2856000
#define SLIDER_VDD_MAX_UV 3104000

struct oneplus8_slider {
	struct i2c_client *down;
	struct i2c_client *up;
	struct regulator *vdd;
	struct input_dev *input;
	struct delayed_work work;
	struct slider_state state;
	bool registered;
	bool running;
	bool vdd_enabled;
};

static int slider_power_on(struct oneplus8_slider *slider)
{
	int ret;

	if (slider->vdd_enabled)
		return 0;
	ret = regulator_set_voltage(slider->vdd, SLIDER_VDD_MIN_UV,
				    SLIDER_VDD_MAX_UV);
	if (ret)
		return ret;
	ret = regulator_enable(slider->vdd);
	if (!ret) {
		slider->vdd_enabled = true;
		msleep(20);
	}
	return ret;
}

static int slider_power_off(struct oneplus8_slider *slider)
{
	int ret;

	if (!slider->vdd_enabled)
		return 0;
	ret = regulator_disable(slider->vdd);
	if (!ret)
		slider->vdd_enabled = false;
	return ret;
}

static int slider_read(struct i2c_client *client, u8 reg, u8 *data, u16 len)
{
	struct i2c_msg msgs[] = {
		{ .addr = client->addr, .len = 1, .buf = &reg },
		{ .addr = client->addr, .flags = I2C_M_RD,
		  .len = len, .buf = data },
	};
	int ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));

	return ret == ARRAY_SIZE(msgs) ? 0 : ret < 0 ? ret : -EIO;
}

static int slider_write(struct i2c_client *client, u8 reg, u8 value)
{
	u8 data[] = { reg, value };
	int ret = i2c_master_send(client, data, sizeof(data));

	return ret == sizeof(data) ? 0 : ret < 0 ? ret : -EIO;
}

static int slider_identify(struct i2c_client *client)
{
	u8 id;
	int ret = slider_read(client, IST8801_REG_DID, &id, 1);

	if (ret)
		return ret;
	return id == IST8801_ID ? 0 : -ENODEV;
}

static int slider_measure(struct i2c_client *client, int *value)
{
	u8 sample[3];
	int ret = slider_read(client, IST8801_REG_STATUS, sample,
			      sizeof(sample));

	if (ret)
		return ret;
	if (!(sample[0] & 0x05))
		return -EAGAIN;
	*value = (s16)((sample[2] << 8) | sample[1]);
	return 0;
}

static int slider_sample(struct oneplus8_slider *slider)
{
	int down, up, previous = slider->state.profile;
	long long start_ms = ktime_to_ms(ktime_get());
	int ret = slider_measure(slider->down, &down);

	if (!ret)
		ret = slider_measure(slider->up, &up);
	if (ret) {
		slider_invalidate(&slider->state);
		return ret;
	}
	if (!slider_consume(&slider->state, down, up, start_ms,
			    ktime_to_ms(ktime_get())))
		return -EAGAIN;
	if (slider->registered && slider->state.profile != previous &&
	    slider->state.profile != SLIDER_UNKNOWN) {
		input_report_abs(slider->input, ABS_SND_PROFILE,
				 slider->state.profile);
		input_sync(slider->input);
		dev_info(&slider->down->dev, "profile %d (down %d, up %d)\n",
			 slider->state.profile, down, up);
	}
	return 0;
}

static int slider_start(struct oneplus8_slider *slider);

static void slider_work(struct work_struct *work)
{
	struct oneplus8_slider *slider =
		container_of(to_delayed_work(work), struct oneplus8_slider, work);
	int ret;

	if (!slider->running) {
		ret = slider_start(slider);
		if (ret)
			goto retry;
		slider->running = true;
	}
	ret = slider_sample(slider);

retry:
	if (ret && ret != -EAGAIN)
		dev_warn_ratelimited(&slider->down->dev,
				     "Hall update failed (%d)\n", ret);
	schedule_delayed_work(&slider->work,
			      msecs_to_jiffies(SLIDER_POLL_MS));
}

static int slider_stop(struct oneplus8_slider *slider);

static int slider_quiesce(struct oneplus8_slider *slider)
{
	int stop_ret = slider->vdd_enabled ? slider_stop(slider) : 0;
	int power_ret = slider_power_off(slider);

	return stop_ret ? stop_ret : power_ret;
}

static int slider_start(struct oneplus8_slider *slider)
{
	int ret = slider_power_on(slider);

	if (ret)
		return ret;
	ret = slider_write(slider->down, IST8801_REG_OPF,
			   IST8801_OPF_10HZ);
	if (ret)
		goto standby;
	ret = slider_write(slider->up, IST8801_REG_OPF,
			   IST8801_OPF_10HZ);
	if (!ret)
		return 0;
standby:
	if (slider_quiesce(slider))
		dev_warn(&slider->down->dev,
			 "failed to quiesce Hall sensors after start failure\n");
	return ret;
}

static int slider_stop(struct oneplus8_slider *slider)
{
	int up_ret = slider_write(slider->up, IST8801_REG_OPF, 0);
	int down_ret = slider_write(slider->down, IST8801_REG_OPF, 0);

	return up_ret ? up_ret : down_ret;
}

static int slider_probe(struct i2c_client *client)
{
	struct oneplus8_slider *slider;
	u32 up_addr;
	int ret, attempt;

	if (client->addr != 0x18 ||
	    !i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -ENODEV;
	ret = of_property_read_u32(client->dev.of_node,
				   "oneplus,up-address", &up_addr);
	if (ret || up_addr != 0x19)
		return -EINVAL;
	slider = devm_kzalloc(&client->dev, sizeof(*slider), GFP_KERNEL);
	if (!slider)
		return -ENOMEM;
	slider->down = client;
	slider->state = slider_initial_state();
	slider->vdd = devm_regulator_get(&client->dev, "vdd");
	if (IS_ERR(slider->vdd))
		return dev_err_probe(&client->dev, PTR_ERR(slider->vdd),
				     "Hall supply unavailable\n");
	slider->up = i2c_new_dummy_device(client->adapter, up_addr);
	if (IS_ERR(slider->up))
		return dev_err_probe(&client->dev, PTR_ERR(slider->up),
				     "Hall companion address unavailable\n");
	ret = slider_power_on(slider);
	if (ret) {
		dev_err_probe(&client->dev, ret, "failed to enable Hall supply\n");
		goto unregister_up;
	}
	for (attempt = 0; attempt < 20; attempt++) {
		ret = slider_identify(slider->down);
		if (!ret)
			ret = slider_identify(slider->up);
		if (!ret)
			break;
		msleep(100);
	}
	if (ret)
		goto stop;
	slider->input = devm_input_allocate_device(&client->dev);
	if (!slider->input) {
		ret = -ENOMEM;
		goto stop;
	}
	slider->input->name = "Alert slider";
	slider->input->id.bustype = BUS_I2C;
	input_set_abs_params(slider->input, ABS_SND_PROFILE,
			     SLIDER_SILENT, SLIDER_RING, 0, 0);
	ret = slider_start(slider);
	if (ret) {
		dev_err_probe(&client->dev, ret, "failed to start Hall sampling\n");
		goto unregister_up;
	}
	slider->running = true;
	/* Publish only a measured initial position. feedbackd queries this
	 * axis immediately when its user service starts. */
	for (attempt = 0; attempt < 30 &&
	     slider->state.profile == SLIDER_UNKNOWN; attempt++) {
		msleep(110);
		ret = slider_sample(slider);
		if (ret && ret != -EAGAIN)
			goto stop;
	}
	if (slider->state.profile == SLIDER_UNKNOWN) {
		ret = -ETIMEDOUT;
		dev_err_probe(&client->dev, ret, "Hall initial profile did not settle\n");
		goto stop;
	}
	slider->input->absinfo[ABS_SND_PROFILE].value = slider->state.profile;
	ret = input_register_device(slider->input);
	if (ret)
		goto stop;
	slider->registered = true;
	i2c_set_clientdata(client, slider);
	INIT_DELAYED_WORK(&slider->work, slider_work);
	schedule_delayed_work(&slider->work,
			      msecs_to_jiffies(SLIDER_POLL_MS));
	return 0;
stop:
	dev_err_probe(&client->dev, ret, "Hall probe failed\n");
	if (slider_quiesce(slider))
		dev_warn(&client->dev, "failed to quiesce Hall sensors after probe failure\n");
unregister_up:
	i2c_unregister_device(slider->up);
	return ret;
}

static void slider_remove(struct i2c_client *client)
{
	struct oneplus8_slider *slider = i2c_get_clientdata(client);

	cancel_delayed_work_sync(&slider->work);
	slider->running = false;
	if (slider_quiesce(slider))
		dev_warn(&client->dev, "failed to quiesce Hall sensors on removal\n");
	i2c_unregister_device(slider->up);
}

static void slider_shutdown(struct i2c_client *client)
{
	struct oneplus8_slider *slider = i2c_get_clientdata(client);

	cancel_delayed_work_sync(&slider->work);
	slider->running = false;
	if (slider_quiesce(slider))
		dev_warn(&client->dev, "failed to quiesce Hall sensors on shutdown\n");
}

static int __maybe_unused slider_suspend(struct device *dev)
{
	struct oneplus8_slider *slider =
		i2c_get_clientdata(to_i2c_client(dev));
	int ret;

	cancel_delayed_work_sync(&slider->work);
	slider_invalidate(&slider->state);
	ret = slider_quiesce(slider);
	slider->running = false;

	if (ret) {
		int restart = slider_start(slider);

		dev_warn(dev, "failed to quiesce Hall sensors for suspend (%d)\n", ret);
		if (restart)
			dev_warn(dev, "failed to restart Hall sensors after aborted suspend (%d)\n", restart);
		slider->running = !restart;
		schedule_delayed_work(&slider->work,
				      msecs_to_jiffies(SLIDER_POLL_MS));
		return ret;
	}
	return 0;
}

static int __maybe_unused slider_resume(struct device *dev)
{
	struct oneplus8_slider *slider =
		i2c_get_clientdata(to_i2c_client(dev));
	int ret = slider_start(slider);

	if (ret)
		dev_warn(dev, "Hall restart deferred after resume (%d)\n", ret);
	slider->running = !ret;
	schedule_delayed_work(&slider->work,
			      msecs_to_jiffies(SLIDER_POLL_MS));
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(slider_pm_ops, slider_suspend, slider_resume);

static const struct of_device_id slider_of_match[] = {
	{ .compatible = "oneplus,ist8801-alert-slider" },
	{ }
};
MODULE_DEVICE_TABLE(of, slider_of_match);

static struct i2c_driver slider_driver = {
	.driver = {
		.name = "oneplus8-alert-slider",
		.of_match_table = slider_of_match,
		.pm = pm_sleep_ptr(&slider_pm_ops),
	},
	.probe = slider_probe,
	.remove = slider_remove,
	.shutdown = slider_shutdown,
};
module_i2c_driver(slider_driver);

MODULE_AUTHOR("Mobile NixOS OnePlus 8 port");
MODULE_DESCRIPTION("OnePlus 8 IST8801 alert slider");
MODULE_LICENSE("GPL");
