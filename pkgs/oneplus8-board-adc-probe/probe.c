// SPDX-License-Identifier: GPL-2.0
/* Bounded development diagnostic; never installed as a production service. */
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/string.h>

#include "adc5-layout.h"
#include "transaction.h"

static bool sample;
module_param(sample, bool, 0);
MODULE_PARM_DESC(sample, "Run twelve board-input conversions; default validates only");

struct board_input {
	unsigned int sid;
	unsigned int gpio;
	u8 mux;
};

static const struct board_input inputs[] = {
	{ 4, 4, 0x52 },
	{ 4, 5, 0x53 },
	{ 4, 9, 0x55 },
	{ 2, 11, 0x53 },
};

static int board_read(void *context, unsigned int offset, unsigned char *buf,
		      unsigned int count)
{
	struct adc5_chip *adc = context;

	return regmap_bulk_read(adc->regmap, adc->base + offset, buf, count);
}

static int board_write(void *context, unsigned int offset,
		       const unsigned char *buf, unsigned int count)
{
	struct adc5_chip *adc = context;

	return regmap_bulk_write(adc->regmap, adc->base + offset, buf, count);
}

static int board_wait(void *context)
{
	ktime_t deadline = ktime_add_ms(ktime_get(), 100);
	u8 status;
	int ret;

	do {
		ret = board_read(context, 0x08, &status, 1);
		if (ret)
			return ret;
		if (status & 0x80)
			return -EIO;
		if ((status & 0x03) == 0x01)
			return 0;
		usleep_range(263, 264);
	} while (ktime_before(ktime_get(), deadline));

	return -ETIMEDOUT;
}

static int board_iio_match(struct device *dev, const void *parent)
{
	return dev->parent == parent;
}

static int board_check_pin(struct adc5_chip *adc, unsigned int gpio)
{
	unsigned int value;
	int ret;

	ret = regmap_read(adc->regmap, 0xc000 + gpio * 0x100 + 0x46, &value);
	if (ret)
		return ret;
	return value ? -EBUSY : 0;
}

static int board_probe_input(const struct board_input *input)
{
	struct board_adc_result result;
	struct module *owner;
	struct iio_dev *indio;
	struct adc5_chip *adc;
	struct device *dev, *iio;
	struct board_adc_io io;
	char name[64];
	u32 base;
	unsigned int index;
	int ret;

	snprintf(name, sizeof(name), "c440000.spmi:pmic@%x:adc@3100", input->sid);
	dev = bus_find_device_by_name(&platform_bus_type, NULL, name);
	if (!dev)
		return -ENODEV;
	if (!device_trylock(dev)) {
		ret = -EBUSY;
		goto put_device;
	}
	if (!dev->driver || strcmp(dev->driver->name, "qcom-spmi-adc5") ||
	    !device_is_compatible(dev, "qcom,spmi-adc5")) {
		ret = -ENODEV;
		goto unlock_device;
	}
	owner = dev->driver->owner;
	if (!owner || !try_module_get(owner)) {
		ret = -ENODEV;
		goto unlock_device;
	}
	iio = bus_find_device(&iio_bus_type, NULL, dev, board_iio_match);
	if (!iio) {
		ret = -ENODEV;
		goto put_module;
	}
	indio = dev_to_iio_dev(iio);
	adc = iio_priv(indio);
	ret = device_property_read_u32(dev, "reg", &base);
	if (ret)
		goto put_iio;
	if (base != 0x3100 || adc->base != base || adc->dev != dev ||
	    adc->regmap != dev_get_regmap(dev->parent, NULL) ||
	    !adc->nchannels || adc->nchannels != indio->num_channels ||
	    adc->iio_chans != indio->channels || !adc->chan_props) {
		ret = -EINVAL;
		goto put_iio;
	}
	io = (struct board_adc_io) {
		.context = adc,
		.read = board_read,
		.write = board_write,
		.wait = board_wait,
	};
	for (index = 0; index < (sample ? 3 : 1); index++) {
		if (!mutex_trylock(&adc->lock)) {
			ret = -EBUSY;
			break;
		}
		ret = board_check_pin(adc, input->gpio);
		if (!ret && sample) {
			reinit_completion(&adc->complete);
			ret = board_adc_sample(&io, input->mux, &result);
			pr_info("oneplus8_board_adc: sid=%u gpio=%u mux=%u index=%u raw=%u uv=%u mv=%u ret=%d restore=%d\n",
				input->sid, input->gpio, input->mux, index,
				result.raw, result.microvolts, result.millivolts,
				ret, result.restore_error);
		}
		if (!ret)
			ret = board_check_pin(adc, input->gpio);
		mutex_unlock(&adc->lock);
		if (ret)
			break;
		if (sample)
			msleep(20);
	}
	pr_info("oneplus8_board_adc: validated sid=%u gpio=%u mux=%u sample=%u ret=%d\n",
		input->sid, input->gpio, input->mux, sample, ret);
put_iio:
	put_device(iio);
put_module:
	module_put(owner);
unlock_device:
	device_unlock(dev);
put_device:
	put_device(dev);
	return ret;
}

static int __init board_adc_init(void)
{
	unsigned int index;
	int ret;

	for (index = 0; index < ARRAY_SIZE(inputs); index++) {
		ret = board_probe_input(&inputs[index]);
		if (ret) {
			pr_err("oneplus8_board_adc: stopped input=%u ret=%d\n", index, ret);
			return ret;
		}
	}
	pr_info("oneplus8_board_adc: complete sample=%u inputs=%zu\n",
		sample, ARRAY_SIZE(inputs));
	return 0;
}

static void __exit board_adc_exit(void)
{
	/* All locks and references are released before init returns. */
}

module_init(board_adc_init);
module_exit(board_adc_exit);
MODULE_DESCRIPTION("Exact-kernel OnePlus 8 board-ID ADC diagnostic");
MODULE_LICENSE("GPL");
