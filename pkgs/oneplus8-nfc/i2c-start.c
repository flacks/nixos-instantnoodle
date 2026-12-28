// SPDX-License-Identifier: GPL-2.0-only
/* Compile-only transport. No registration, userspace entry or line control. */
#ifdef __KERNEL__
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/i2c.h>
#include <linux/ktime.h>
#include <linux/slab.h>
#endif

#include "exchange.h"

/* Caller-owned for the entire handoff, independent of the scratch buffer.
 * An attempted transfer can reach the chip even when the host reports an
 * error. Neither a protocol reset nor freeing memory proves power-off.
 */
enum op8_state {
	OP8_UNTOUCHED,
	OP8_WAKE_ATTEMPTED,
	OP8_COMMAND_ATTEMPTED,
	OP8_INITIALIZED,
	OP8_FINISH_BLOCKED,
	OP8_RESET_CONFIRMED,
};

struct op8_session {
	struct i2c_client *client;
	void *ctx;
	int (*qualified)(void *ctx);
	int (*level)(void *ctx);
	enum op8_state state;
	bool closed;
};

struct op8_bus {
	struct op8_session *session;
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

	bus->session->state = OP8_WAKE_ATTEMPTED;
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
	bus->session->state = OP8_COMMAND_ATTEMPTED;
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
 * It must serialize both operations on the same session with state initially
 * OP8_UNTOUCHED and closed false. Close before releasing any resources.
 * No owner exists yet. This object must stay out of the observers.
 */
static int op8_run_session(struct op8_session *s, bool finish)
{
	struct op8_nci_io io = {
		.now_ms = op8_now, .ready = op8_check, .irq_high = op8_irq_level,
		.wait_ms = op8_wait, .wake = op8_wake,
		.send = op8_send, .recv = op8_recv,
	};
	struct op8_bus *bus;
	int ret;

	if (!s)
		return -EINVAL;
	if (s->closed || s->state != (finish ? OP8_INITIALIZED : OP8_UNTOUCHED))
		return -EALREADY;
	/* A failed finish must not be retried on a later idle IRQ. */
	if (finish)
		s->state = OP8_FINISH_BLOCKED;
	if (IS_ERR_OR_NULL(s->client) || !s->qualified || !s->level)
		return -EINVAL;
	bus = kmalloc(sizeof(*bus), GFP_KERNEL);
	if (!bus)
		return -ENOMEM;
	bus->session = s;
	io.ctx = bus;
	if (finish) {
		struct op8_nci_window w = { .io = &io };

		w.start = w.last = io.now_ms(io.ctx);
		ret = op8_reset_keep(&w);
		if (!ret)
			ret = op8_level(&w, 0);
	} else {
		ret = op8_nci_start(&io);
	}
	if (!ret)
		s->state = finish ? OP8_RESET_CONFIRMED : OP8_INITIALIZED;
	kfree(bus);
	return ret;
}

static int __used op8_start_session(struct op8_session *s)
{
	return op8_run_session(s, false);
}

/* Explicit, simulated protocol finish only. Never call from error cleanup. */
static int __used op8_finish_session(struct op8_session *s)
{
	return op8_run_session(s, true);
}

/* Local cancellation after the synchronous calls return. Preserve evidence
 * of the last attempted operation and invalidate access before teardown.
 */
static void __used op8_close_session(struct op8_session *s)
{
	s->closed = true;
	s->client = NULL;
	s->ctx = NULL;
	s->qualified = NULL;
	s->level = NULL;
}
