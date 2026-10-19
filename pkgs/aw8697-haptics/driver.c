// SPDX-License-Identifier: GPL-2.0-only
/* AW8697 continuous force feedback. The board supplies the actuator limits.
 * Currently qualified for development with the OnePlus 8 170 Hz actuator.
 * No factory calibration, RAM waveform or external trigger support is claimed.
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pm.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include "core.h"

struct aw8697 {
	struct device *dev;
	struct input_dev *input;
	struct regmap *regmap;
	struct gpio_desc *reset;
	struct aw8697_io io;
	struct aw8697_profile profile;
	struct work_struct work;
	struct mutex io_lock;
	spinlock_t state_lock;
	unsigned int magnitude;
	bool opened, suspended, removing, faulted;
	bool initialized; /* Protected by io_lock. */
};

static int aw_read(void *data, unsigned int reg, unsigned int *value)
{
	return regmap_read(((struct aw8697 *)data)->regmap, reg, value);
}

static int aw_write(void *data, unsigned int reg, unsigned int value)
{
	return regmap_write(((struct aw8697 *)data)->regmap, reg, value);
}

static void aw_reset(void *data, bool asserted)
{
	gpiod_set_value_cansleep(((struct aw8697 *)data)->reset, asserted);
}

static void aw_delay(void *data, unsigned int ms)
{
	usleep_range(ms * 1000, ms * 1000 + 500);
}

static void aw_work(struct work_struct *work)
{
	struct aw8697 *h = container_of(work, struct aw8697, work);
	unsigned long flags;
	unsigned int magnitude;
	int error;

	mutex_lock(&h->io_lock);
	spin_lock_irqsave(&h->state_lock, flags);
	magnitude = h->opened && !h->suspended && !h->removing && !h->faulted ?
		h->magnitude : 0;
	spin_unlock_irqrestore(&h->state_lock, flags);
	if (!h->initialized)
		goto out;
	error = magnitude ? aw8697_start(&h->io, &h->profile, magnitude) :
		aw8697_stop(&h->io);
	if (error) {
		/* The core has asserted reset; require a fresh open/resume to retry. */
		h->initialized = false;
		spin_lock_irqsave(&h->state_lock, flags);
		h->faulted = true;
		h->magnitude = 0;
		spin_unlock_irqrestore(&h->state_lock, flags);
		dev_err_ratelimited(h->dev, "playback failed (%d), reset held\n", error);
	}
out:
	mutex_unlock(&h->io_lock);
}

static int aw_play(struct input_dev *input, void *data, struct ff_effect *effect)
{
	struct aw8697 *h = input_get_drvdata(input);
	unsigned long flags;
	int error = 0;

	/* ff-memless calls this under its event spinlock: never sleep here.
	 * Queue under our state lock so teardown cannot cancel before enqueue. */
	spin_lock_irqsave(&h->state_lock, flags);
	if (!h->opened || h->suspended || h->removing || h->faulted) {
		error = -EBUSY;
	} else {
		h->magnitude = max(effect->u.rumble.strong_magnitude,
				   effect->u.rumble.weak_magnitude);
		schedule_work(&h->work);
	}
	spin_unlock_irqrestore(&h->state_lock, flags);
	return error;
}

static int aw_open(struct input_dev *input)
{
	struct aw8697 *h = input_get_drvdata(input);
	unsigned long flags;
	int error;

	mutex_lock(&h->io_lock);
	spin_lock_irqsave(&h->state_lock, flags);
	error = h->removing || h->suspended ? -EBUSY : 0;
	spin_unlock_irqrestore(&h->state_lock, flags);
	if (error)
		goto out;
	error = aw8697_initialize(&h->io);
	h->initialized = !error;
	spin_lock_irqsave(&h->state_lock, flags);
	h->opened = !error;
	h->faulted = !!error;
	h->magnitude = 0;
	spin_unlock_irqrestore(&h->state_lock, flags);
out:
	mutex_unlock(&h->io_lock);
	return error;
}

enum aw_quiesce_reason { AW_CLOSE, AW_SUSPEND, AW_REMOVE };

static void aw_quiesce(struct aw8697 *h, enum aw_quiesce_reason reason)
{
	unsigned long flags;

	spin_lock_irqsave(&h->state_lock, flags);
	if (reason == AW_CLOSE)
		h->opened = false;
	else if (reason == AW_SUSPEND)
		h->suspended = true;
	else
		h->removing = true;
	h->magnitude = 0;
	spin_unlock_irqrestore(&h->state_lock, flags);
	if (reason == AW_SUSPEND) {
		int id;

		/* Stop ff-memless timers as well as the hardware, preserving uploaded
		 * effect IDs. Otherwise a pending repeat can restart after resume. */
		spin_lock_irqsave(&h->input->event_lock, flags);
		for (id = 0; id < h->input->ff->max_effects; id++)
			input_ff_event(h->input, EV_FF, id, 0);
		spin_unlock_irqrestore(&h->input->event_lock, flags);
	}
	cancel_work_sync(&h->work);
	mutex_lock(&h->io_lock);
	if (h->initialized && aw8697_stop(&h->io))
		dev_warn(h->dev, "stop unconfirmed; holding reset\n");
	aw_reset(h, true);
	h->initialized = false;
	mutex_unlock(&h->io_lock);
}

static void aw_close(struct input_dev *input)
{
	aw_quiesce(input_get_drvdata(input), AW_CLOSE);
}

static int aw_suspend(struct device *dev)
{
	aw_quiesce(dev_get_drvdata(dev), AW_SUSPEND);
	return 0;
}

static int aw_resume(struct device *dev)
{
	struct aw8697 *h = dev_get_drvdata(dev);
	unsigned long flags;
	bool opened;
	int error = 0;

	mutex_lock(&h->io_lock);
	spin_lock_irqsave(&h->state_lock, flags);
	opened = h->opened && !h->removing;
	spin_unlock_irqrestore(&h->state_lock, flags);
	if (opened)
		error = aw8697_initialize(&h->io);
	h->initialized = opened && !error;
	spin_lock_irqsave(&h->state_lock, flags);
	h->magnitude = 0; /* Never replay an effect from before suspend. */
	h->faulted = !!error;
	h->suspended = false;
	spin_unlock_irqrestore(&h->state_lock, flags);
	mutex_unlock(&h->io_lock);
	return error;
}

static DEFINE_SIMPLE_DEV_PM_OPS(aw_pm, aw_suspend, aw_resume);

static const struct regmap_config aw_regmap = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0x7c,
	.cache_type = REGCACHE_NONE,
};

static int aw_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct input_dev *input;
	struct aw8697 *h;
	int error;

	h = devm_kzalloc(dev, sizeof(*h), GFP_KERNEL);
	if (!h)
		return -ENOMEM;
	h->dev = dev;
	if (device_property_read_u32(dev, "awinic,resonance-frequency-hz", &h->profile.frequency_hz) ||
	    device_property_read_u32(dev, "awinic,drive-level", &h->profile.drive) ||
	    device_property_read_u32(dev, "awinic,overdrive-level", &h->profile.overdrive) ||
	    h->profile.frequency_hz != 170 || !h->profile.drive || h->profile.drive > 54 ||
	    !h->profile.overdrive || h->profile.overdrive > 54)
		return dev_err_probe(dev, -EINVAL, "missing or unsupported actuator limits\n");
	h->regmap = devm_regmap_init_i2c(client, &aw_regmap);
	if (IS_ERR(h->regmap))
		return PTR_ERR(h->regmap);
	h->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(h->reset))
		return dev_err_probe(dev, PTR_ERR(h->reset), "cannot own reset GPIO\n");
	if (!gpiod_is_active_low(h->reset))
		return dev_err_probe(dev, -EINVAL, "reset must be active low\n");
	h->io = (struct aw8697_io){ h, aw_read, aw_write, aw_reset, aw_delay };
	mutex_init(&h->io_lock);
	spin_lock_init(&h->state_lock);
	INIT_WORK(&h->work, aw_work);
	i2c_set_clientdata(client, h);
	error = aw8697_initialize(&h->io);
	aw_reset(h, true);
	if (error)
		return dev_err_probe(dev, error, "controller initialization failed\n");
	input = devm_input_allocate_device(dev);
	if (!input)
		return -ENOMEM;
	h->input = input;
	input->name = "Awinic AW8697 haptics";
	input->id.bustype = BUS_I2C;
	input->open = aw_open;
	input->close = aw_close;
	input_set_drvdata(input, h);
	input_set_capability(input, EV_FF, FF_RUMBLE);
	error = input_ff_create_memless(input, NULL, aw_play);
	if (error)
		return error;
	return input_register_device(input);
}

static void aw_remove(struct i2c_client *client)
{
	/* Permanent fence remains in force while devres unregisters the input. */
	aw_quiesce(i2c_get_clientdata(client), AW_REMOVE);
}

static const struct i2c_device_id aw_ids[] = {
	{ "aw8697-haptics" }, { }
};
MODULE_DEVICE_TABLE(i2c, aw_ids);
static const struct of_device_id aw_of_match[] = {
	{ .compatible = "awinic,aw8697" }, { }
};
MODULE_DEVICE_TABLE(of, aw_of_match);
static struct i2c_driver aw_driver = {
	.driver = {
		.name = "aw8697-haptics",
		.of_match_table = aw_of_match,
		.pm = pm_sleep_ptr(&aw_pm),
	},
	.probe = aw_probe,
	.remove = aw_remove,
	.shutdown = aw_remove,
	.id_table = aw_ids,
};
module_i2c_driver(aw_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("AW8697 continuous haptics with explicit actuator limits");
