// SPDX-License-Identifier: GPL-2.0-only
/* Synthetic NCI traces only. Each slot permits exactly one transfer. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "exchange.h"

enum slot {
	KEEP_WAKE, KEEP_TX, RESET_H, RESET_B, KEPT_H, KEPT_B,
	INIT_WAKE, INIT_TX, INIT_H, INIT_B, END
};
enum fault { NONE, SHORT, ERROR, NOT_READY, IRQ_ERROR, WAIT_ERROR };

struct trace {
	struct {
		unsigned int len;
		unsigned char bytes[255];
	} frame[END];
	unsigned long long now;
	int delay[END];
	unsigned int low[END], waits, final_irq_ms;
	enum slot step, at;
	enum fault fault;
	int value;
	bool ready, sampled, finishing;
};

/* Same three replies as test_startup.py. IRQ may stay high from RESET_B
 * through KEPT_H when the notification is already buffered. */
static const struct trace good = {
	.now = 100,
	.frame = {
		[KEEP_WAKE] = {1, {0}},
		[KEEP_TX] = {4, {0x20, 0, 1, 0}},
		[RESET_H] = {3, {0x40, 0, 1}},
		[RESET_B] = {1, {0}},
		[KEPT_H] = {3, {0x60, 0, 9}},
		[KEPT_B] = {9, {2, 0, 0x20, 4, 4, 0xa4, 1, 0x10, 0x22}},
		[INIT_WAKE] = {1, {0}},
		[INIT_TX] = {5, {0x20, 1, 2, 0, 0}},
		[INIT_H] = {3, {0x40, 1, 19}},
		[INIT_B] = {19, {0, 0, 0, 0, 0, 1, 0, 1, 0xff, 0x40, 1, 0, 1, 2, 1, 0, 2, 1, 0x80}},
	},
};

static bool tx(enum slot i) { return i == KEEP_WAKE || i == KEEP_TX || i == INIT_WAKE || i == INIT_TX; }
static bool header(enum slot i) { return i == RESET_H || i == KEPT_H || i == INIT_H; }
static unsigned long long clock_ms(void *ctx) { return ((struct trace *)ctx)->now; }

static int confirm(void *ctx)
{
	struct trace *t = ctx;
	if (t->step == t->at && t->fault == NOT_READY)
		return t->value;
	t->ready = true;
	return 1;
}

static int level(void *ctx)
{
	struct trace *t = ctx;
	enum slot i = t->step;
	assert(i <= END && t->ready);
	bool last = i == (t->finishing ? INIT_WAKE : END);
	if (last)
		t->now += t->final_irq_ms;
	if (i == t->at && t->fault == IRQ_ERROR)
		return t->value;
	if (last)
		return 0;
	t->sampled = tx(i) || !t->low[i];
	return !tx(i) && t->sampled;
}

static int tick(void *ctx)
{
	struct trace *t = ctx;
	assert(t->step < END && !tx(t->step) && t->low[t->step] && !t->sampled);
	assert(++t->waits <= 10000);
	if (t->step == t->at && t->fault == WAIT_ERROR)
		return t->value;
	--t->low[t->step];
	++t->now;
	return 0;
}

static int transfer(struct trace *t, unsigned int len)
{
	enum slot i = t->step;
	assert(i < END && t->ready && len && len == t->frame[i].len);
	assert(t->sampled);
	t->ready = t->sampled = false;
	++t->step;
	t->now += t->delay[i];
	if (i == t->at && t->fault == SHORT)
		return (int)len - 1;
	if (i == t->at && t->fault == ERROR)
		return t->value ? t->value : -EIO;
	return (int)len;
}

static int wake(void *ctx)
{
	struct trace *t = ctx;

	assert(t->step == KEEP_WAKE || t->step == INIT_WAKE);
	return transfer(t, 1);
}

static int transmit(void *ctx, const unsigned char *data, unsigned int len)
{
	struct trace *t = ctx;
	enum slot i = t->step;
	assert(i == KEEP_TX || i == INIT_TX);
	int rc = transfer(t, len);
	assert(!memcmp(data, t->frame[i].bytes, len));
	return rc;
}

static int receive(void *ctx, unsigned char *data, unsigned int len)
{
	struct trace *t = ctx;
	enum slot i = t->step;
	assert(!tx(i));
	int rc = transfer(t, len);
	if (rc > 0)
		memcpy(data, t->frame[i].bytes, rc);
	return rc;
}

static void check(struct trace *t, bool success, enum slot stop)
{
	const struct op8_nci_io io = {
		.ctx = t, .now_ms = clock_ms, .ready = confirm, .irq_high = level,
		.wait_ms = tick, .wake = wake, .send = transmit, .recv = receive,
	};
	struct op8_nci_window window = { .io = &io };
	struct op8_identity id = {0};
	int rc = op8_nci_start(&window, &id);
	assert(success ? rc == 0 : rc < 0);
	assert(t->step == stop);
}

static int refuse(void *ctx)
{
	return ((struct trace *)ctx)->value;
}

static void unexpected_release(void *ctx, int sent)
{
	(void)ctx;
	(void)sent;
	assert(0);
}

static void check_command_hooks(void)
{
	struct trace t = good;
	struct op8_identity id = {0};
	struct op8_nci_io io = {
		.ctx = &t, .now_ms = clock_ms, .ready = confirm, .irq_high = level,
		.wait_ms = tick, .wake = wake, .send = transmit, .recv = receive,
		.begin_command = refuse,
	};
	struct op8_nci_window w = { .io = &io };

	assert(op8_nci_start(&w, &id) == -EINVAL);
	io.end_command = unexpected_release;
	io.begin_command = NULL;
	assert(op8_nci_start(&w, &id) == -EINVAL);
	io.begin_command = refuse;
	t.value = -EBUSY;
	assert(op8_nci_start(&w, &id) == -EBUSY);
	t.value = 1;
	assert(op8_nci_start(&w, &id) == -EIO);
	assert(!t.step && !t.waits);
}

static void failures(enum slot i)
{
	struct trace t;
	for (enum fault f = SHORT; f <= ERROR; ++f) {
		t = good;
		t.at = i;
		t.fault = f;
		check(&t, false, i + 1);
	}
	for (int val = -1; val <= 2; ++val) {
		if (val != 1) {
			t = good;
			t.at = i;
			t.fault = NOT_READY;
			t.value = val;
			check(&t, false, i);
		}
		if (tx(i) ? val != 0 : (val < 0 || val > 1)) {
			t = good;
			t.at = i;
			t.fault = IRQ_ERROR;
			t.value = val;
			check(&t, false, i);
		}
	}
	t = good;
	t.delay[i] = 5000;
	check(&t, false, i + 1);
	t = good;
	t.delay[i] = -1;
	check(&t, false, i + 1);
	if (!tx(i)) {
		t = good;
		t.low[i] = 5000;
		check(&t, false, i);
		/* Error, stalled clock, and unexpected positive wait result. */
		for (int val = -1; val <= 1; ++val) {
			t = good;
			t.low[i] = 1;
			t.at = i;
			t.fault = WAIT_ERROR;
			t.value = val;
			check(&t, false, i);
			assert(t.waits == 1);
		}
	}
	if (header(i)) {
		for (int pos = 0; pos < 3; ++pos) {
			t = good;
			/* Fragmented packet, wrong opcode, or empty payload. */
			if (pos == 2)
				t.frame[i].bytes[pos] = 0;
			else
				t.frame[i].bytes[pos] ^= pos == 0 ? 0x10 : 1;
			check(&t, false, i + 1);
		}
	}
}

#include "test_i2c.h"

int main(void)
{
	check_command_hooks();
	check_adapter();
	struct op8_identity id = {0};
	assert(op8_nci_start(NULL, &id) < 0);
	assert(op8_nci_start(&(struct op8_nci_window){0}, &id) < 0);
	assert(op8_nci_start(&(struct op8_nci_window){.io = &(struct op8_nci_io){0}}, &id) < 0);
	struct trace t = good;
	check(&t, true, END);
	assert(!t.waits);
	t = good;
	t.low[RESET_H] = 4000;
	t.low[KEPT_H] = 999;
	t.low[INIT_H] = 4999;
	check(&t, true, END);
	assert(t.waits == 9998);
	t = good;
	t.delay[RESET_B] = 4999;
	t.delay[KEPT_B] = 1;
	check(&t, false, INIT_WAKE);
	for (enum slot i = KEEP_WAKE; i < END; ++i)
		failures(i);

	static const struct {
		enum slot slot;
		unsigned int pos, value;
	} malformed[] = {
		{RESET_B, 0, 1},
		{KEPT_B, 0, 1}, {KEPT_B, 1, 1}, {KEPT_B, 2, 0x10}, {KEPT_B, 4, 255},
		{KEPT_B, 3, 0xff}, {KEPT_B, 5, 0x61}, {KEPT_B, 6, 0x12},
		{INIT_B, 0, 1}, {INIT_B, 13, 0}, {INIT_B, 13, 1}, {INIT_B, 13, 3},
		{INIT_B, 17, 6},
	};
	for (unsigned int n = 0; n < sizeof(malformed) / sizeof(*malformed); ++n) {
		enum slot i = malformed[n].slot;
		t = good;
		t.frame[i].bytes[malformed[n].pos] = malformed[n].value;
		check(&t, false, i + 1);
	}
	/* Reject unknown reset sizes before the payload. Allow a full INIT. */
	t = good;
	t.frame[KEPT_H].bytes[2] = t.frame[KEPT_B].len = 255;
	t.frame[KEPT_B].bytes[4] = 250;
	check(&t, false, KEPT_B);
	t = good;
	t.frame[INIT_H].bytes[2] = t.frame[INIT_B].len = 255;
	t.frame[INIT_B].bytes[17] = 237;
	check(&t, true, END);
	t = good;
	t.frame[RESET_H].bytes[2] = t.frame[RESET_B].len = 2;
	check(&t, false, RESET_B);
	t = good;
	t.frame[KEPT_H].bytes[2] = t.frame[KEPT_B].len = 4;
	check(&t, false, KEPT_B);
	t = good;
	t.frame[INIT_H].bytes[2] = t.frame[INIT_B].len = 13;
	check(&t, false, INIT_B);
	puts("Synthetic NCI startup and transfer failure checks passed");
	return 0;
}
