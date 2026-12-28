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
	OP8_NEW,
	OP8_START_BLOCKED,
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
	struct op8_identity identity;
	/* Sequential submissions across startup (1..10) and finish (11..16).
	 * last_result is the unmodified core return for the last submission.
	 * status also includes validation, timeout and pre-dispatch failures.
	 */
	unsigned int submitted;
	int last_result;
	int status;
	enum op8_stop_reason reason;
	bool closed;
};

struct op8_bus {
	struct op8_session *session;
	struct op8_nci_window window;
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

/* The caller pins the client, its adapter and the session through
 * teardown. These callbacks run synchronously on the same thread.
 */
static int op8_lock(struct op8_bus *bus, bool read)
{
	struct i2c_adapter *adapter = bus->session->client->adapter;
	struct op8_nci_window *w = &bus->window;
	int ret;

	while (!i2c_trylock_bus(adapter, I2C_LOCK_SEGMENT)) {
		unsigned long long before = w->last;

		usleep_range(1000, 1100);
		/* An earlier interruption cannot be undone by a later idle
		 * sample. Stop on the first observed change while waiting.
		 */
		ret = op8_expect(w, read);
		if (ret)
			return ret;
		if (w->last == before)
			return op8_stop(w, OP8_TIME, -EIO);
	}
	return 0;
}

static int op8_begin_command(void *ctx)
{
	return op8_lock(ctx, false);
}

static void op8_unlock(struct op8_bus *bus)
{
	i2c_unlock_bus(bus->session->client->adapter, I2C_LOCK_SEGMENT);
}

static void op8_end_command(void *ctx, int sent)
{
	op8_unlock(ctx);
	if (sent)
		usleep_range(1000, 1100);
}

/* The segment covers a wake plus its write, or one read. Use two
 * single-message transfers to preserve STOP between the writes.
 * Qualification and IRQ callbacks cannot sleep or access the bus.
 */
static int op8_locked_transfer(struct op8_bus *bus, unsigned int len, bool read)
{
	struct op8_session *s = bus->session;
	struct i2c_adapter *adapter = s->client->adapter;
	struct i2c_msg msg = {
		.addr = s->client->addr, .flags = read ? I2C_M_RD : 0,
		.len = len, .buf = bus->buf,
	};
	int ret;

	ret = op8_expect(&bus->window, read);
	if (ret)
		return ret;
	if (!read)
		s->state = len == 1 ? OP8_WAKE_ATTEMPTED : OP8_COMMAND_ATTEMPTED;
	s->submitted++;
	ret = __i2c_transfer(adapter, &msg, 1);
	s->last_result = ret;
	if (ret != 1)
		return op8_stop(&bus->window, OP8_TRANSFER, ret < 0 ? ret : -EIO);
	return len;
}

static int op8_wake(void *ctx)
{
	struct op8_bus *bus = ctx;

	bus->buf[0] = 0;
	return op8_locked_transfer(bus, 1, false);
}

static int op8_send(void *ctx, const unsigned char *data, unsigned int len)
{
	struct op8_bus *bus = ctx;

	if (len < 2 || len > sizeof(bus->buf))
		return -EINVAL;
	memcpy(bus->buf, data, len);
	return op8_locked_transfer(bus, len, false);
}

static int op8_recv(void *ctx, unsigned char *data, unsigned int len)
{
	struct op8_bus *bus = ctx;
	int ret;

	if (!len || len > sizeof(bus->buf))
		return -EINVAL;
	ret = op8_lock(bus, true);
	if (ret)
		return ret;
	ret = op8_locked_transfer(bus, len, true);
	op8_unlock(bus);
	if (ret == (int)len)
		memcpy(data, bus->buf, len);
	return ret;
}

/* The eventual owner must pin the verified client, prevent suspend and
 * competing control throughout, and validate power/clock and pin ownership.
 * Serialize both operations on one initially zeroed session with
 * client and callbacks assigned. Close before releasing any resources.
 * No owner exists yet. This object must stay out of the observers.
 */
static int op8_run_session(struct op8_session *s, bool finish)
{
	struct op8_nci_io io = {
		.now_ms = op8_now, .ready = op8_check, .irq_high = op8_irq_level,
		.begin_command = op8_begin_command, .end_command = op8_end_command,
		.wait_ms = op8_wait, .wake = op8_wake,
		.send = op8_send, .recv = op8_recv,
	};
	struct op8_bus *bus;
	int ret;

	if (!s)
		return -EINVAL;
	if (s->closed || s->state != (finish ? OP8_INITIALIZED : OP8_NEW))
		return -EALREADY;
	/* Consume either operation even if the first sample refuses it. */
	s->state = finish ? OP8_FINISH_BLOCKED : OP8_START_BLOCKED;
	s->reason = OP8_SETUP;
	if (IS_ERR_OR_NULL(s->client) || !s->qualified || !s->level) {
		ret = -EINVAL;
		goto done;
	}
	bus = kmalloc(sizeof(*bus), GFP_KERNEL);
	if (!bus) {
		ret = -ENOMEM;
		goto done;
	}
	bus->session = s;
	io.ctx = bus;
	bus->window.io = &io;
	bus->window.reason = OP8_NO_ERROR;
	if (finish) {
		struct op8_nci_window *w = &bus->window;

		w->start = w->last = io.now_ms(io.ctx);
		ret = op8_reset_keep(w, &s->identity, 1);
		if (!ret)
			ret = op8_expect(w, 0);
	} else {
		ret = op8_nci_start(&bus->window, &s->identity);
	}
	if (!ret)
		s->state = finish ? OP8_RESET_CONFIRMED : OP8_INITIALIZED;
	s->reason = bus->window.reason;
	kfree(bus);
done:
	s->status = ret;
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
