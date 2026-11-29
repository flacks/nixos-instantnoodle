// SPDX-License-Identifier: GPL-2.0-only
/* Shared, owner-scoped OnePlus 8 board sequence. The caller supplies NAME.
 * GPIOs and delays are those already exercised on a OnePlus 8 test handset. Before use, verify
 * all four lines are unclaimed GPIO input / pull-down / 2 mA in debugfs.
 */
#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/driver.h>
#include <linux/gpio/machine.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/pinctrl/pinconf-generic.h>
#include <linux/pinctrl/machine.h>
#include <linux/platform_device.h>


static int sensor_id = -1;
static bool mappings_registered, lookup_registered;
enum { ID, IRQ, RESET, POWER, PIN_COUNT };
static const char * const names[PIN_COUNT] = { "id", "irq", "reset", "power" };
static struct gpio_desc *pins[PIN_COUNT];
static bool saved[PIN_COUNT];
static struct platform_device *pdev;
static struct pinctrl *pinctrl;
static struct pinctrl_state *baseline_state, *stock_state;
static bool bias_touched;
static unsigned long pull_up[] = { PIN_CONF_PACKED(PIN_CONFIG_BIAS_PULL_UP, 1) };
static unsigned long pull_down[] = { PIN_CONF_PACKED(PIN_CONFIG_BIAS_PULL_DOWN, 1) };
static unsigned long no_pull[] = { PIN_CONF_PACKED(PIN_CONFIG_BIAS_DISABLE, 1) };
static const struct pinctrl_map mappings[] = {
	PIN_MAP_CONFIGS_GROUP(NAME, "stock", "f100000.pinctrl", "gpio77", pull_up),
	PIN_MAP_CONFIGS_GROUP(NAME, "stock", "f100000.pinctrl", "gpio23", no_pull),
	PIN_MAP_CONFIGS_GROUP(NAME, "baseline", "f100000.pinctrl", "gpio77", pull_down),
	PIN_MAP_CONFIGS_GROUP(NAME, "baseline", "f100000.pinctrl", "gpio23", pull_down),
};
static bool outputs_touched;
static bool irq_requested;
static int irq_number;
static atomic_t irq_count = ATOMIC_INIT(0);
static atomic_t irq_storm = ATOMIC_INIT(0);

/* All descriptors use physical polarity to keep the stock sequence explicit. */
static struct gpiod_lookup_table lookup = {
	.dev_id = NAME,
	.table = {
		GPIO_LOOKUP("f100000.pinctrl", 77, "id", GPIO_ACTIVE_HIGH),
		GPIO_LOOKUP("f100000.pinctrl", 23, "irq", GPIO_ACTIVE_HIGH),
		GPIO_LOOKUP("f100000.pinctrl", 68, "reset", GPIO_ACTIVE_HIGH),
		GPIO_LOOKUP("f100000.pinctrl", 125, "power", GPIO_ACTIVE_HIGH),
		{},
	},
};

static int snapshot(unsigned int pin)
{
	/* Caller must verify unclaimed GPIO mux, 2 mA, input, pull-down in
	 * debugfs. This driver lacks per-pin config_get: its group-only API
	 * is selected below, with host hardware readback during strap-only.
	 */
	if (gpiod_get_direction(pins[pin]) != 1)
		return -EBUSY;
	saved[pin] = true;
	return 0;
}

static irqreturn_t fingerprint_irq(int irq, void *data)
{
	if (atomic_inc_return(&irq_count) >= 32 &&
	    atomic_cmpxchg(&irq_storm, 0, 1) == 0)
		disable_irq_nosync(irq);
	return IRQ_HANDLED;
}

static int identify(bool observe_bias)
{
	int i, sample, ret;

	bias_touched = true;
	ret = pinctrl_select_state(pinctrl, stock_state);
	if (ret)
		return ret;
	/* Bounded input-only window for the host to verify actual pin bias. */
	if (observe_bias)
		msleep(10000);
	for (i = 0; i < 3; i++) {
		msleep(10);
		sample = gpiod_get_value_cansleep(pins[ID]);
		if (sample < 0)
			return sample;
		if (i && sample != sensor_id)
			return -EAGAIN;
		sensor_id = sample;
		pr_info(NAME ": stock pull-up sample=%d id=%d\n", i, sample);
	}
	pr_info(NAME ": strap selects %s; chip ID is not yet queried\n",
		sensor_id ? "G5 / gfp9608" : "G6 / gfp9638");
	return 0;
}

static int check_output(unsigned int pin, int value)
{
	return gpiod_get_direction(pins[pin]) == 0 &&
		gpiod_get_value_cansleep(pins[pin]) == value ? 0 : -EIO;
}

static int power_on(void)
{
	int ret;

	outputs_touched = true;
	ret = gpiod_direction_output(pins[RESET], 0);
	if (ret)
		return ret;
	ret = gpiod_direction_output(pins[POWER], 0);
	if (ret)
		return ret;
	if (check_output(RESET, 0) || check_output(POWER, 0))
		return -EIO;
	irq_number = gpiod_to_irq(pins[IRQ]);
	if (irq_number < 0)
		return irq_number;
	/* The previous handler was freed during board release. Count only
	 * interrupts from this power cycle, before registering the new handler.
	 */
	atomic_set(&irq_count, 0);
	atomic_set(&irq_storm, 0);
	ret = request_threaded_irq(irq_number, NULL, fingerprint_irq,
				   IRQF_TRIGGER_RISING | IRQF_ONESHOT, NAME, pdev);
	if (ret)
		return ret;
	irq_requested = true;
	gpiod_set_value_cansleep(pins[POWER], 1);
	msleep(30);
	ret = check_output(POWER, 1);
	if (ret)
		return ret;
	/* Reset was held low throughout the initial power rise. */
	gpiod_set_value_cansleep(pins[RESET], 0);
	msleep(5);
	gpiod_set_value_cansleep(pins[RESET], 1);
	msleep(10);
	ret = check_output(RESET, 1);
	if (ret)
		return ret;
	msleep(100);
	pr_info(NAME ": power/reset readback matched; IRQ level=%d rising edges=%d storm=%d\n",
		gpiod_get_value_cansleep(pins[IRQ]), atomic_read(&irq_count),
		atomic_read(&irq_storm));
	return atomic_read(&irq_storm) ? -EOVERFLOW : 0;
}

static int restore(void)
{
	int ret = 0, err, i;

	if (irq_requested) {
		free_irq(irq_number, pdev);
		irq_requested = false;
	}
	if (outputs_touched) {
		/* Assert reset, remove power and settle before releasing either pin. */
		err = gpiod_direction_output(pins[RESET], 0);
		if (err)
			ret = err;
		err = gpiod_direction_output(pins[POWER], 0);
		if (err)
			ret = err;
		msleep(30);
		if (check_output(RESET, 0) || check_output(POWER, 0))
			ret = -EIO;
		/* Keep ownership and low outputs if power-off readback fails. */
		if (ret)
			return ret;
	}
	for (i = PIN_COUNT - 1; i >= 0; i--) {
		if (!saved[i])
			continue;
		err = gpiod_direction_input(pins[i]);
		if (err)
			ret = err;
		if (gpiod_get_direction(pins[i]) != 1)
			ret = -EIO;
	}
	if (bias_touched) {
		err = pinctrl_select_state(pinctrl, baseline_state);
		if (err)
			ret = err;
	}
	return ret;
}

static int board_acquire(void)
{
	int ret, i;

	if (!(of_machine_is_compatible("oneplus,instantnoodle") ||
	      of_machine_is_compatible("oneplus,instantnoodlet")) ||
	    !of_machine_is_compatible("qcom,sm8250"))
		return -ENODEV;
	ret = pinctrl_register_mappings(mappings, ARRAY_SIZE(mappings));
	if (ret)
		return ret;
	mappings_registered = true;
	gpiod_add_lookup_table(&lookup);
	lookup_registered = true;
	pdev = platform_device_register_simple(NAME, -1, NULL, 0);
	if (IS_ERR(pdev)) {
		ret = PTR_ERR(pdev);
		return ret;
	}
	for (i = 0; i < PIN_COUNT; i++) {
		pins[i] = devm_gpiod_get(&pdev->dev, names[i], GPIOD_ASIS);
		if (IS_ERR(pins[i])) {
			ret = PTR_ERR(pins[i]);
			return ret;
		}
		ret = snapshot(i);
		if (ret)
			return ret;
	}
	pinctrl = pinctrl_get(&pdev->dev);
	if (IS_ERR(pinctrl)) {
		ret = PTR_ERR(pinctrl);
		return ret;
	}
	baseline_state = pinctrl_lookup_state(pinctrl, "baseline");
	if (IS_ERR(baseline_state)) {
		ret = PTR_ERR(baseline_state);
		return ret;
	}
	stock_state = pinctrl_lookup_state(pinctrl, "stock");
	if (IS_ERR(stock_state)) {
		ret = PTR_ERR(stock_state);
		return ret;
	}
	return 0;
}

static int board_release(void)
{
	int ret = restore();

	if (ret)
		return ret;
	if (!IS_ERR_OR_NULL(pinctrl))
		pinctrl_put(pinctrl);
	if (!IS_ERR_OR_NULL(pdev))
		platform_device_unregister(pdev);
	if (lookup_registered)
		gpiod_remove_lookup_table(&lookup);
	if (mappings_registered)
		pinctrl_unregister_mappings(mappings);
	return 0;
}
