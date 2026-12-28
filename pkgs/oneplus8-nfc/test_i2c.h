// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the actual Linux binding with a fake I²C bus. */
#include <stdlib.h>
#include <stdint.h>

#define IS_ERR_OR_NULL(p) (!(p) || (uintptr_t)(p) >= (uintptr_t)-4095)
#define GFP_KERNEL 0
#define I2C_FUNC_I2C 1
#define I2C_M_RD 1
#define I2C_LOCK_SEGMENT 2
#define __used
#define READ_ONCE(x) (x)
#define ktime_to_ms(x) (x)
struct i2c_adapter { int nr, retries; bool raw; };
struct i2c_client { struct i2c_adapter *adapter; int addr, flags; };

struct i2c_msg { unsigned int addr, flags, len; unsigned char *buf; };
static struct {
	struct i2c_adapter *held;
	enum slot at;
	unsigned int busy, waits, delay, messages;
	enum fault while_busy;
	int value;
	bool waiting, lose_ready, flip_irq, retries, extra;
} lock;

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
	assert(!lock.held && !lock.waiting && allocation && allocation == p);
	allocation = NULL;
	free(p);
}

static unsigned long long ktime_get(void) { return wire.now; }
static void usleep_range(int lo, int hi)
{
	assert(lo == 1000 && hi == 1100);
	assert(!lock.held);
	if (lock.waiting) {
		lock.waiting = false;
		++lock.waits;
		++wire.now;
		if (lock.while_busy != NONE) {
			wire.at = wire.step;
			wire.fault = lock.while_busy;
			wire.value = lock.value;
		}
	} else if (!wire.ready) {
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

/* Change the environment on acquisition or just after a wake. */
static void inject_change(struct i2c_adapter *a)
{
	wire.now += lock.delay;
	if (lock.flip_irq || lock.lose_ready) {
		wire.at = wire.step;
		wire.fault = lock.flip_irq ? IRQ_ERROR : NOT_READY;
		wire.value = lock.flip_irq && tx(wire.step);
	}
	if (lock.retries)
		a->retries = 1;
}

static bool i2c_trylock_bus(struct i2c_adapter *a, unsigned int flags)
{
	assert(flags == I2C_LOCK_SEGMENT && !lock.held && !lock.waiting);
	assert(wire.ready && wire.sampled && wire.step < END);
	if (wire.step == lock.at) {
		if (lock.busy) {
			--lock.busy;
			lock.waiting = true;
			return false;
		}
		inject_change(a);
	}
	lock.messages = 0;
	lock.held = a;
	/* A dispatch must use fresh samples taken after the lock. */
	wire.ready = wire.sampled = false;
	return true;
}

static void i2c_unlock_bus(struct i2c_adapter *a, unsigned int flags)
{
	assert(flags == I2C_LOCK_SEGMENT && lock.held == a);
	lock.held = NULL;
}

static int __i2c_transfer(struct i2c_adapter *a, struct i2c_msg *m, int num)
{
	int ret;

	/* The write following the wake must use the same acquisition.
	 * A read must be the sole transfer on its own acquisition.
	 */
	assert(lock.messages == (unsigned int)(wire.step == KEEP_TX || wire.step == INIT_TX));
	++lock.messages;
	assert(lock.held == a && a->nr == 1 && !a->retries && num == 1);
	assert(m->addr == 0x28 && m->flags == (tx(wire.step) ? 0 : I2C_M_RD));
	if (m->flags == I2C_M_RD)
		ret = receive(&wire, m->buf, m->len);
	else if (m->len == 1) {
		assert(!m->buf[0]);
		ret = wake(&wire);
		if (ret == 1 && lock.at == wire.step)
			inject_change(a);
	} else {
		ret = transmit(&wire, m->buf, m->len);
	}
	if (ret < 0)
		return ret;
	/* The I2C core reports complete messages rather than bytes. */
	if (lock.extra && lock.at + 1 == wire.step)
		return 2;
	return ret == (int)m->len;
}

#include "i2c-start.c"

/* A second entry must return before allocating, waiting or touching the bus. */
static void stopped(struct op8_session *s, enum op8_state expected)
{
	enum slot step = wire.step;
	unsigned int waits = wire.waits, pauses = settles;
	unsigned int count = s->submitted;
	int result = s->last_result, status = s->status;
	enum op8_stop_reason reason = s->reason;

	assert(!lock.held && !lock.waiting && !allocation && s->state == expected);
	assert((reason == OP8_NO_ERROR) == !status);
	nomem = true;
	assert(op8_start_session(s) == -EALREADY);
	if (s->closed || expected != OP8_INITIALIZED)
		assert(op8_finish_session(s) == -EALREADY);
	nomem = false;
	assert(!allocation && s->state == expected);
	assert(wire.step == step && wire.waits == waits && settles == pauses);
	assert(s->submitted == count && s->last_result == result && s->status == status);
	assert(s->reason == reason);
}

static void cancel(struct op8_session *s)
{
	enum op8_state last = s->state;
	unsigned int count = s->submitted;
	int result = s->last_result, status = s->status;
	enum op8_stop_reason reason = s->reason;

	op8_close_session(s);
	op8_close_session(s);
	assert(s->closed && !s->client && !s->ctx && !s->qualified && !s->level);
	stopped(s, last);
	assert(s->submitted == count && s->last_result == result && s->status == status);
	assert(s->reason == reason);
}

static void check_finish(struct op8_session *s)
{
	/* Each fixture represents an independent, successfully started device.
	 * Reuse the first six scripted transfers. There must never be an INIT.
	 */
	struct op8_session run;
	for (enum slot i = KEEP_WAKE; i < INIT_WAKE; ++i) {
		for (enum fault f = SHORT; f <= NOT_READY; ++f) {
			run = *s;
			wire = good;
			wire.finishing = true;
			wire.at = i;
			wire.fault = f;
			assert(op8_finish_session(&run) < 0);
			assert(wire.step == i + (f != NOT_READY));
			stopped(&run, !wire.step ? OP8_FINISH_BLOCKED :
				wire.step == KEEP_TX ? OP8_WAKE_ATTEMPTED :
				OP8_COMMAND_ATTEMPTED);
		}
	}
	static const struct {
		enum slot at;
		enum fault fault;
		int value, elapsed, expected;
		enum op8_state state;
	} cases[] = {
		{KEEP_WAKE, IRQ_ERROR, 1, 0, -EBUSY, OP8_FINISH_BLOCKED},
		{KEEP_TX, IRQ_ERROR, 1, 0, -EBUSY, OP8_WAKE_ATTEMPTED},
		{KEEP_WAKE, ERROR, -EAGAIN, 0, -EAGAIN, OP8_WAKE_ATTEMPTED},
		{INIT_WAKE, IRQ_ERROR, 1, 0, -EBUSY, OP8_COMMAND_ATTEMPTED},
		{INIT_WAKE, NOT_READY, 0, 0, -EBUSY, OP8_COMMAND_ATTEMPTED},
		{INIT_WAKE, NONE, 0, 4999, -ETIMEDOUT, OP8_COMMAND_ATTEMPTED},
		{INIT_WAKE, NONE, 0, 4998, 0, OP8_RESET_CONFIRMED},
	};
	for (unsigned int i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
		run = *s;
		wire = good;
		wire.finishing = true;
		wire.at = cases[i].at;
		wire.fault = cases[i].fault;
		wire.value = cases[i].value;
		wire.final_irq_ms = cases[i].elapsed;
		assert(op8_finish_session(&run) == cases[i].expected);
		assert(wire.step == cases[i].at + (cases[i].fault == ERROR));
		stopped(&run, cases[i].state);
	}
	run = *s;
	wire = good;
	wire.finishing = true;
	run.client = (struct i2c_client *)(intptr_t)-EBUSY;
	assert(op8_finish_session(&run) == -EINVAL && !wire.step);
	run.client = s->client;
	stopped(&run, OP8_FINISH_BLOCKED);
	run = *s;
	run.level = NULL;
	assert(op8_finish_session(&run) == -EINVAL && !wire.step);
	run.level = s->level;
	stopped(&run, OP8_FINISH_BLOCKED);
	run = *s;
	nomem = true;
	assert(op8_finish_session(&run) == -ENOMEM && !wire.step);
	stopped(&run, OP8_FINISH_BLOCKED);
	run = *s;
	wire.frame[KEPT_B].bytes[1] = 1;
	assert(op8_finish_session(&run) == -EPROTO && wire.step == INIT_WAKE);
	stopped(&run, OP8_COMMAND_ATTEMPTED);

	wire = good;
	wire.finishing = true;
	wire.low[RESET_H] = 3;
	wire.low[KEPT_H] = 2;
	assert(!op8_finish_session(s) && wire.step == INIT_WAKE && wire.waits == 5);
	stopped(s, OP8_RESET_CONFIRMED);
	cancel(s);
	puts("Single KEEP_CONFIG finish, expiry, pending IRQ and no retry passed");
}

/* The non-GPI GENI path considers SE DMA at 32 bytes. Model the return
 * values at that boundary through the Linux adapter, not just the parser.
 * Never split an NCI payload to stay below the threshold. No DMA runs here.
 */
static void check_payloads(const struct op8_session *fresh)
{
	static const unsigned int sizes[] = {31, 32, 255};
	static const struct {
		enum fault fault;
		int elapsed, result;
	} cases[] = {
		{NONE, 0, 0}, {SHORT, 0, -EIO}, {ERROR, 0, -ETIMEDOUT},
		/* The successful command's settle already consumed one ms. */
		{NONE, 4998, 0}, {NONE, 4999, -ETIMEDOUT},
	};

	for (unsigned int i = 0; i < sizeof(sizes) / sizeof(*sizes); ++i) {
		unsigned int len = sizes[i];

		/* Neither reset permits an oversized identity. Stop at the header. */
		for (int finish = 0; finish <= 1; ++finish) {
			struct op8_session s = *fresh;
			int ret;

			wire = good;
			if (finish) {
				assert(!op8_start_session(&s));
				wire = good;
				wire.finishing = true;
			}
			wire.frame[KEPT_H].bytes[2] = len;
			ret = finish ? op8_finish_session(&s) : op8_start_session(&s);
			assert(ret == -EPROTO && wire.step == KEPT_B);
			stopped(&s, OP8_COMMAND_ATTEMPTED);
			cancel(&s);
		}
		for (unsigned int j = 0; j < sizeof(cases) / sizeof(*cases); ++j) {
			struct op8_session s = *fresh;
			int ret;

			wire = good;
			wire.frame[INIT_H].bytes[2] = len;
			wire.frame[INIT_B].len = len;
			wire.frame[INIT_B].bytes[17] = len - 18;
			wire.at = INIT_B;
			wire.fault = cases[j].fault;
			wire.value = -ETIMEDOUT;
			wire.delay[INIT_B] = cases[j].elapsed;
			ret = op8_start_session(&s);
			assert(ret == cases[j].result && wire.step == END);
			stopped(&s, ret ? OP8_COMMAND_ATTEMPTED : OP8_INITIALIZED);
			cancel(&s);
		}
	}
	puts("Unsplit 31, 32 and 255 byte replies, short reads and deadlines passed");
}

static void check_dispatch(const struct op8_session *fresh)
{
	static const struct {
		unsigned int busy, delay;
		bool flip_irq, lose_ready, retries, extra;
		int expected;
	} cases[] = {
		{ .busy = 5000, .expected = -ETIMEDOUT },
		{ .busy = 2, .delay = 5000, .expected = -ETIMEDOUT },
		{ .busy = 2, .flip_irq = true, .expected = -EBUSY },
		{ .busy = 2, .lose_ready = true, .expected = -EBUSY },
		{ .busy = 2, .retries = true, .expected = -ENODEV },
		{ .busy = 2, .extra = true, .expected = -EIO },
		{ .busy = 2, .expected = 0 },
	};

	for (int finish = 0; finish <= 1; ++finish) {
		for (enum slot i = KEEP_WAKE; i < (finish ? INIT_WAKE : END); ++i) {
			for (unsigned int j = 0; j < sizeof(cases) / sizeof(*cases); ++j) {
				struct op8_session s = *fresh;
				bool command = i == KEEP_TX || i == INIT_TX;
				int ret, expected = cases[j].expected;

				wire = good;
				if (finish) {
					assert(!op8_start_session(&s));
					wire = good;
					wire.finishing = true;
				}
				lock.at = i;
				lock.busy = cases[j].busy;
				lock.delay = cases[j].delay;
				lock.flip_irq = cases[j].flip_irq;
				lock.lose_ready = cases[j].lose_ready;
				lock.retries = cases[j].retries;
				lock.extra = cases[j].extra;
				ret = finish ? op8_finish_session(&s) : op8_start_session(&s);
				assert(!lock.held && !lock.waiting && !allocation);
				s.client->adapter->retries = 0;
				/* Even a full window of competing traffic scheduled
				 * between the two writes must never get the segment.
				 */
				if (command && cases[j].busy == 5000)
					expected = 0;
				assert(ret == expected && s.status == ret);
				/* One ms of the budget was spent settling before RX. */
				if (command)
					assert(!lock.waits && lock.busy == cases[j].busy);
				else if (cases[j].busy == 5000)
					assert(lock.waits == 5000U - !tx(i));
				else
					assert(lock.waits == cases[j].busy);
				if (!ret)
					assert(wire.step == (finish ? INIT_WAKE : END));
				else
					assert(wire.step == i + cases[j].extra);
				assert(s.submitted == (unsigned int)wire.step + (finish ? END : 0));
				assert(s.last_result == (cases[j].extra ? 2 : !!s.submitted));
				memset(&lock, 0, sizeof(lock));
				if (!ret)
					stopped(&s, finish ? OP8_RESET_CONFIRMED : OP8_INITIALIZED);
				else if (wire.step == KEEP_WAKE && !finish)
					stopped(&s, OP8_START_BLOCKED);
				else if (wire.step == KEEP_WAKE)
					stopped(&s, OP8_FINISH_BLOCKED);
				else if (wire.step == KEEP_TX || wire.step == INIT_TX)
					stopped(&s, OP8_WAKE_ATTEMPTED);
				else
					stopped(&s, OP8_COMMAND_ATTEMPTED);
				cancel(&s);
			}
		}
	}
	puts("112 segment contention, qualification and message count cases passed");
}

/* The I2C return and the protocol outcome are independent. Even if the
 * last message completed, a timeout must never authorize another write.
 */
static void check_interrupted(const struct op8_session *fresh)
{
	static const int results[] = { -ENXIO, -EAGAIN, -EIO, -EPROTO, -ETIMEDOUT, 0, 1 };

	for (int finish = 0; finish <= 1; ++finish) {
		for (enum slot i = KEEP_WAKE; i < (finish ? INIT_WAKE : END); ++i) {
			for (unsigned int j = 0; j < sizeof(results) / sizeof(*results); ++j) {
				struct op8_session s = *fresh;
				int result = results[j], ret;

				wire = good;
				if (finish) {
					assert(!op8_start_session(&s));
					wire = good;
					wire.finishing = true;
				}
				wire.at = i;
				if (result < 0) {
					wire.fault = ERROR;
					wire.value = result;
				} else if (!result) {
					wire.fault = SHORT;
				} else {
					wire.delay[i] = 5000;
				}
				ret = finish ? op8_finish_session(&s) : op8_start_session(&s);
				assert(ret == (result < 0 ? result : result ? -ETIMEDOUT : -EIO));
				assert(s.status == ret && s.last_result == result);
				assert(s.reason == (result == 1 ? OP8_TIME : OP8_TRANSFER));
				assert(wire.step == i + 1 && s.submitted == i + 1 + (finish ? END : 0));
				assert(!lock.held && !lock.waiting && !allocation);
				stopped(&s, i == KEEP_WAKE || i == INIT_WAKE ?
					OP8_WAKE_ATTEMPTED : OP8_COMMAND_ATTEMPTED);
				cancel(&s);
			}
		}
	}
	puts("112 interrupted transfers retained position and core result without retry");
}

/* Revoke the handoff during the first sleep of every segment wait.
 * There is no separate acquisition for a command following a wake.
 */
static void check_withdrawal(const struct op8_session *fresh)
{
	unsigned int tested = 0;

	for (int finish = 0; finish <= 1; ++finish) {
		for (enum slot i = KEEP_WAKE; i < (finish ? INIT_WAKE : END); ++i) {
			if (i == KEEP_TX || i == INIT_TX)
				continue;
			for (int fault = 0; fault < 3; ++fault) {
				struct op8_session s = *fresh;
				enum op8_stop_reason reason;
				int ret;

				wire = good;
				if (finish) {
					assert(!op8_start_session(&s));
					wire = good;
					wire.finishing = true;
				}
				lock.at = i;
				lock.busy = 5000;
				if (!fault) {
					lock.while_busy = NOT_READY;
					lock.value = -ECANCELED;
					reason = OP8_NOT_READY;
				} else {
					lock.while_busy = IRQ_ERROR;
					lock.value = fault == 1 ? -ECANCELED : tx(i);
					reason = fault == 1 ? OP8_IRQ_INVALID :
						tx(i) ? OP8_IRQ_PENDING : OP8_IRQ_LOST;
				}
				ret = finish ? op8_finish_session(&s) : op8_start_session(&s);
				assert(ret == (fault == 2 ? -EBUSY : -ECANCELED));
				assert(s.reason == reason && s.status == ret);
				assert(lock.waits == 1 && lock.busy == 4999);
				assert(!lock.held && !lock.waiting && !allocation);
				assert(wire.step == i && s.submitted == i + (finish ? END : 0));
				assert(s.last_result == !!s.submitted);
				memset(&lock, 0, sizeof(lock));
				wire.fault = NONE;
				stopped(&s, i != KEEP_WAKE ? OP8_COMMAND_ATTEMPTED :
					finish ? OP8_FINISH_BLOCKED : OP8_START_BLOCKED);
				cancel(&s);
				++tested;
			}
		}
	}
	assert(tested == 39);
	puts("39 withdrawn handoffs stopped on the first segment wait");
}

/* Each pair has the same errno, transfer count and raw result. */
static void check_reasons(const struct op8_session *fresh)
{
	for (int i = 0; i < 2; ++i) {
		struct op8_session s = *fresh;

		/* Pending at entry or first seen after acquiring the segment.
		 * Neither can be overwritten by starting again on a quiet line.
		 */
		wire = good;
		if (i) {
			lock.at = KEEP_WAKE;
			lock.flip_irq = true;
		} else {
			wire.at = KEEP_WAKE;
			wire.fault = IRQ_ERROR;
			wire.value = 1;
		}
		assert(op8_start_session(&s) == -EBUSY);
		assert(!wire.step && !s.submitted && !s.last_result);
		assert(s.reason == OP8_IRQ_PENDING);
		assert(!lock.held && !lock.waiting && !allocation);
		memset(&lock, 0, sizeof(lock));
		wire = good;
		assert(op8_start_session(&s) == -EALREADY);
		assert(!wire.step && !s.submitted && s.status == -EBUSY);
		stopped(&s, OP8_START_BLOCKED);
		cancel(&s);
		s = *fresh;
		wire = good;
		if (i) {
			wire.at = RESET_B;
			wire.fault = NOT_READY;
			wire.value = -EPROTO;
		} else {
			wire.frame[RESET_H].bytes[2] = 0;
		}
		assert(op8_start_session(&s) == -EPROTO);
		assert(s.submitted == RESET_B && s.last_result == 1);
		assert(s.reason == (i ? OP8_NOT_READY : OP8_HEADER));
		cancel(&s);
		s = *fresh;
		wire = good;
		wire.at = END;
		wire.fault = i ? NOT_READY : IRQ_ERROR;
		wire.value = !i;
		assert(op8_start_session(&s) == -EBUSY);
		assert(s.submitted == END && s.last_result == 1);
		assert(s.reason == (i ? OP8_NOT_READY : OP8_IRQ_PENDING));
		cancel(&s);
	}
}

static void check_identity(const struct op8_session *fresh)
{
	for (unsigned int size = 9; size <= 10; ++size) {
		for (unsigned int chip = 0xa3; chip <= 0xa4; ++chip) {
			struct trace sample = good;
			struct op8_session s = *fresh;
			unsigned char *data = sample.frame[KEPT_B].bytes;

			sample.frame[KEPT_H].bytes[2] = sample.frame[KEPT_B].len = size;
			data[4] = size - 5;
			if (size == 10) {
				memmove(data + 6, data + 5, 4);
				data[5] = 0;
			}
			data[size - 4] = chip;
			wire = sample;
			assert(!op8_start_session(&s));
			for (unsigned int j = 0; j < size; ++j) {
				struct op8_session changed = s;

				wire = sample;
				wire.finishing = true;
				wire.frame[KEPT_B].bytes[j] ^= 1;
				assert(op8_finish_session(&changed) == -EPROTO);
				assert(changed.reason == OP8_BODY);
				stopped(&changed, OP8_COMMAND_ATTEMPTED);
			}
			wire = sample;
			wire.finishing = true;
			assert(!op8_finish_session(&s));
			cancel(&s);
		}
	}
	puts("SN100 reset candidates and identity changes passed");
}

static void check_adapter(void)
{
	struct i2c_adapter a = { .nr = 1, .raw = true };
	struct i2c_client c = { .adapter = &a, .addr = 0x28 };
	const struct op8_session fresh = {
		.client = &c, .ctx = &wire, .qualified = confirm, .level = level,
	};
	struct op8_session s = fresh;

	wire = good;
	assert(op8_start_session(NULL) == -EINVAL);
	assert(op8_finish_session(NULL) == -EINVAL);
	assert(op8_finish_session(&s) == -EALREADY);
	s.client = (struct i2c_client *)(intptr_t)-ENODEV;
	assert(op8_start_session(&s) == -EINVAL && !wire.step);
	assert(s.reason == OP8_SETUP);
	s.client = &c;
	cancel(&s);
	s = fresh;
	nomem = true;
	assert(op8_start_session(&s) == -ENOMEM);
	nomem = false;
	stopped(&s, OP8_START_BLOCKED);
	s = fresh;
	c.addr = 0x18;
	assert(op8_start_session(&s) == -ENODEV);
	c.addr = 0x28;
	stopped(&s, OP8_START_BLOCKED);
	s = fresh;
	c.flags = 1;
	assert(op8_start_session(&s) == -ENODEV);
	c.flags = 0;
	stopped(&s, OP8_START_BLOCKED);
	s = fresh;
	a.nr = 0;
	assert(op8_start_session(&s) == -ENODEV);
	a.nr = 1;
	stopped(&s, OP8_START_BLOCKED);
	s = fresh;
	a.retries = 1;
	assert(op8_start_session(&s) == -ENODEV);
	a.retries = 0;
	stopped(&s, OP8_START_BLOCKED);
	s = fresh;
	a.raw = false;
	assert(op8_start_session(&s) == -ENODEV);
	a.raw = true;
	assert(!wire.step && !allocation);
	stopped(&s, OP8_START_BLOCKED);
	s = fresh;
	wire.fault = NOT_READY;
	wire.at = KEEP_TX;
	assert(op8_start_session(&s) == -EBUSY && wire.step == KEEP_TX);
	stopped(&s, OP8_WAKE_ATTEMPTED);
	cancel(&s);
	for (int i = 0; i < 3; ++i) {
		s = fresh;
		wire = good;
		if (!i) {
			wire.fault = ERROR;
			wire.value = -EAGAIN;
		} else if (i == 1) {
			wire.delay[KEEP_WAKE] = 5000;
		} else {
			wire.at = KEEP_TX;
			wire.fault = IRQ_ERROR;
			wire.value = 1;
		}
		assert(op8_start_session(&s) == (!i ? -EAGAIN : i == 1 ? -ETIMEDOUT : -EBUSY));
		assert(wire.step == KEEP_TX);
		stopped(&s, OP8_WAKE_ATTEMPTED);
	}
	s = fresh;
	wire = good;
	wire.low[RESET_H] = 3;
	wire.low[KEPT_B] = 2;
	assert(!op8_start_session(&s) && !allocation);
	assert(wire.step == END && wire.waits == 5 && settles == 2);
	stopped(&s, OP8_INITIALIZED);
	cancel(&s);
	s = fresh;
	wire = good;
	assert(!op8_start_session(&s));
	check_finish(&s);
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
		s = fresh;
		wire.at = END;
		wire.fault = completion[i].fault;
		wire.value = completion[i].value;
		wire.final_irq_ms = completion[i].elapsed;
		assert(op8_start_session(&s) == completion[i].expected);
		assert(wire.step == END && !wire.waits && !allocation);
		stopped(&s, completion[i].expected ? OP8_COMMAND_ATTEMPTED : OP8_INITIALIZED);
		cancel(&s);
	}
	for (enum slot i = KEEP_WAKE; i < END; ++i) {
		for (enum fault f = SHORT; f <= NOT_READY; ++f) {
			wire = good;
			wire.at = i;
			wire.fault = f;
			s = fresh;
			assert(op8_start_session(&s) < 0 && !allocation);
			if (wire.step == KEEP_WAKE)
				stopped(&s, OP8_START_BLOCKED);
			else if (wire.step == KEEP_TX || wire.step == INIT_TX)
				stopped(&s, OP8_WAKE_ATTEMPTED);
			else
				stopped(&s, OP8_COMMAND_ATTEMPTED);
			assert(wire.step == i + (f != NOT_READY));
		}
	}
	check_payloads(&fresh);
	check_identity(&fresh);
	check_dispatch(&fresh);
	check_interrupted(&fresh);
	check_withdrawal(&fresh);
	check_reasons(&fresh);
	puts("I2C wake, exact transfers, bus guards and cleanup passed");
}
