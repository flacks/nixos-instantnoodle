/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <errno.h>

#define NAME "test"
#define IRQF_TRIGGER_RISING 1
#define IRQF_ONESHOT 2
#define IRQ_HANDLED 1
#define pr_info(...) ((void)0)
typedef int irqreturn_t;
typedef int atomic_t;
enum { ID, IRQ, RESET, POWER, PIN_COUNT };
static int pin_values[PIN_COUNT], *pins[PIN_COUNT];
static bool outputs_touched, irq_requested, disabled;
static int irq_number, irq_count, irq_storm, edges = 1, disables;
static void *pdev = (void *)1;
static irqreturn_t (*handler)(int, void *);

static int atomic_inc_return(atomic_t *value)
{
	return ++*value;
}

static int atomic_cmpxchg(atomic_t *value, int old, int replacement)
{
	int previous = *value;

	if (previous == old)
		*value = replacement;
	return previous;
}

static int atomic_read(atomic_t *value)
{
	return *value;
}

#define atomic_set(value, replacement) (*(value) = (replacement))

static void disable_irq_nosync(int irq)
{
	assert(irq == 23);
	disabled = true;
	disables++;
}

static int gpiod_direction_output(int *pin, int value)
{
	*pin = value;
	return 0;
}

static void gpiod_set_value_cansleep(int *pin, int value)
{
	*pin = value;
}

static int check_output(unsigned int pin, int value)
{
	return *pins[pin] == value ? 0 : -EIO;
}

static int gpiod_to_irq(int *pin)
{
	assert(pin == pins[IRQ]);
	return 23;
}

static int request_threaded_irq(int irq, void *primary,
				irqreturn_t (*thread)(int, void *), int flags,
				const char *name, void *device)
{
	assert(!irq_requested && irq == 23 && !primary && device == pdev);
	assert(flags == (IRQF_TRIGGER_RISING | IRQF_ONESHOT));
	handler = thread;
	disabled = false;
	return 0;
}

static void msleep(int milliseconds)
{
	if (milliseconds == 100)
		for (int i = 0; i < edges && !disabled; i++)
			assert(handler(23, pdev) == IRQ_HANDLED);
}

/* BOARD_SOURCE */

int main(void)
{
	for (int i = 0; i < PIN_COUNT; i++)
		pins[i] = &pin_values[i];
	for (int cycle = 0; cycle < 64; cycle++) {
		assert(!power_on());
		assert(irq_count == 1 && !irq_storm && !disabled);
		/* Previous handler has been freed by board_release(). */
		irq_requested = false;
	}
	assert(!disables);
	edges = 100;
	assert(power_on() == -EOVERFLOW);
	assert(irq_count == 32 && irq_storm && disables == 1);
	puts("Per-session IRQ count and storm cap checks passed");
	return 0;
}
