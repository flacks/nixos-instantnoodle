// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the actual Linux binding with a fake I²C bus. */
#include <stdlib.h>

#define GFP_KERNEL 0
#define I2C_FUNC_I2C 1
#define __used
#define READ_ONCE(x) (x)
#define ktime_to_ms(x) (x)
struct i2c_adapter { int nr, retries; bool raw; };
struct i2c_client { struct i2c_adapter *adapter; int addr, flags; };

static struct trace wire;
static void *allocation;
static bool nomem;
static unsigned int settles;

static void *kmalloc(size_t size, int flags)
{
	assert(!allocation && flags == GFP_KERNEL);
	return allocation = nomem ? NULL : malloc(size);
}

static void kfree(void *p)
{
	assert(allocation && allocation == p);
	allocation = NULL;
	free(p);
}

static unsigned long long ktime_get(void) { return wire.now; }
static void usleep_range(int lo, int hi)
{
	assert(lo == 1000 && hi == 1100);
	if (!wire.ready) {
		assert(wire.step == RESET_H || wire.step == INIT_H);
		++settles;
		++wire.now;
	} else {
		assert(tick(&wire) == 0);
	}
}

static bool i2c_check_functionality(struct i2c_adapter *a, unsigned int func)
{
	return func == I2C_FUNC_I2C && a->raw;
}

static int i2c_master_send(const struct i2c_client *c,
			   const unsigned char *data, unsigned int len)
{
	assert(c->addr == 0x28 && c->adapter->nr == 1);
	if (len == 1) {
		assert(!data[0]);
		return wake(&wire);
	}
	return transmit(&wire, data, len);
}

static int i2c_master_recv(const struct i2c_client *c,
			   unsigned char *data, unsigned int len)
{
	assert(c->addr == 0x28 && c->adapter->nr == 1);
	return receive(&wire, data, len);
}

#include "i2c-start.c"

static void check_adapter(void)
{
	struct i2c_adapter a = { .nr = 1, .raw = true };
	struct i2c_client c = { .adapter = &a, .addr = 0x28 };
	struct op8_session s = { &c, &wire, confirm, level };

	wire = good;
	assert(op8_start_session(NULL) == -EINVAL);
	nomem = true;
	assert(op8_start_session(&s) == -ENOMEM);
	nomem = false;
	c.addr = 0x18;
	assert(op8_start_session(&s) == -ENODEV);
	c.addr = 0x28;
	c.flags = 1;
	assert(op8_start_session(&s) == -ENODEV);
	c.flags = 0;
	a.nr = 0;
	assert(op8_start_session(&s) == -ENODEV);
	a.nr = 1;
	a.retries = 1;
	assert(op8_start_session(&s) == -ENODEV);
	a.retries = 0;
	a.raw = false;
	assert(op8_start_session(&s) == -ENODEV);
	a.raw = true;
	assert(!wire.step && !allocation);
	wire.low[RESET_H] = 3;
	wire.low[KEPT_B] = 2;
	assert(!op8_start_session(&s) && !allocation);
	assert(wire.step == END && wire.waits == 5 && settles == 2);
	/* Final qualification uses the INIT budget, including its 1 ms settle.
	 * No more transfers or waits are allowed, even with another IRQ.
	 */
	static const struct {
		enum fault fault;
		int value, elapsed, expected;
	} completion[] = {
		{NOT_READY, 0, 0, -EBUSY},
		{NOT_READY, -ENODEV, 0, -ENODEV},
		{IRQ_ERROR, 1, 0, -EBUSY},
		{IRQ_ERROR, 2, 0, -EIO},
		{IRQ_ERROR, -ENODEV, 0, -ENODEV},
		{NONE, 0, 4998, 0},
		{NONE, 0, 4999, -ETIMEDOUT},
	};
	for (unsigned int i = 0; i < sizeof(completion) / sizeof(*completion); ++i) {
		wire = good;
		wire.at = END;
		wire.fault = completion[i].fault;
		wire.value = completion[i].value;
		wire.final_irq_ms = completion[i].elapsed;
		assert(op8_start_session(&s) == completion[i].expected);
		assert(wire.step == END && !wire.waits && !allocation);
	}
	for (enum slot i = KEEP_WAKE; i < END; ++i) {
		for (enum fault f = SHORT; f <= NOT_READY; ++f) {
			wire = good;
			wire.at = i;
			wire.fault = f;
			assert(op8_start_session(&s) < 0 && !allocation);
			assert(wire.step == i + (f != NOT_READY));
		}
	}
	puts("I2C wake, exact transfers, bus guards and cleanup passed");
}
