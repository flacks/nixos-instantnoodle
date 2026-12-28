// SPDX-License-Identifier: GPL-2.0-only
/* Compile-only transport. No registration, userspace entry or line control. */
#ifdef __KERNEL__
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/ktime.h>
#include <linux/slab.h>
#endif

#include "exchange.h"

struct op8_session {
	struct i2c_client *client;
	void *ctx;
	int (*qualified)(void *ctx);
	int (*level)(void *ctx);
};

struct op8_bus {
	const struct op8_session *session;
	unsigned char buf[255];
};

static unsigned long long op8_now(void *ctx)
{
	(void)ctx;
	return ktime_to_ms(ktime_get());
}

static int op8_wait(void *ctx)
{
	(void)ctx;
	usleep_range(1000, 1100);
	return 0;
}

static int op8_check(void *ctx)
{
	struct op8_bus *bus = ctx;
	const struct op8_session *s = bus->session;
	const struct i2c_client *c = s->client;

	if (c->addr != 0x28 || c->flags || !c->adapter || c->adapter->nr != 1 ||
	    READ_ONCE(c->adapter->retries) != 0 ||
	    !i2c_check_functionality(c->adapter, I2C_FUNC_I2C))
		return -ENODEV;
	return s->qualified(s->ctx);
}

static int op8_irq_level(void *ctx)
{
	struct op8_bus *bus = ctx;
	const struct op8_session *s = bus->session;

	return s->level(s->ctx);
}

static int op8_wake(void *ctx)
{
	struct op8_bus *bus = ctx;

	bus->buf[0] = 0;
	return i2c_master_send(bus->session->client, bus->buf, 1);
}

static int op8_send(void *ctx, const unsigned char *data, unsigned int len)
{
	struct op8_bus *bus = ctx;
	int ret;

	if (!len || len > sizeof(bus->buf))
		return -EINVAL;
	memcpy(bus->buf, data, len);
	ret = i2c_master_send(bus->session->client, bus->buf, len);
	if (ret == (int)len)
		usleep_range(1000, 1100);
	return ret;
}

static int op8_recv(void *ctx, unsigned char *data, unsigned int len)
{
	struct op8_bus *bus = ctx;
	int ret;

	if (!len || len > sizeof(bus->buf))
		return -EINVAL;
	ret = i2c_master_recv(bus->session->client, bus->buf, len);
	if (ret == (int)len)
		memcpy(data, bus->buf, len);
	return ret;
}

/* The eventual owner must pin the verified client, prevent suspend and
 * competing control throughout, and validate power/clock and pin ownership.
 * No owner exists yet. This object must stay out of the observer.
 */
static int __used op8_start_session(const struct op8_session *s)
{
	struct op8_nci_io io = {
		.now_ms = op8_now, .ready = op8_check, .irq_high = op8_irq_level,
		.wait_ms = op8_wait, .wake = op8_wake,
		.send = op8_send, .recv = op8_recv,
	};
	struct op8_bus *bus;
	int ret;

	if (!s || !s->client || !s->qualified || !s->level)
		return -EINVAL;
	bus = kmalloc(sizeof(*bus), GFP_KERNEL);
	if (!bus)
		return -ENOMEM;
	bus->session = s;
	io.ctx = bus;
	ret = op8_nci_start(&io);
	kfree(bus);
	return ret;
}
