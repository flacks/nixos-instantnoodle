// SPDX-License-Identifier: GPL-2.0-only
/* One bounded NCI 2.x startup. No board-specific binding or power control. */
#ifndef OP8_NCI_EXCHANGE_H
#define OP8_NCI_EXCHANGE_H

#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#else
#include <errno.h>
#include <string.h>
#endif

/*
 * Caller owns the controller exclusively throughout. ready must return 1
 * only with stable power and clock, normal firmware mode and no shared
 * owner. irq_high returns 0/1. wait_ms advances the clock by at least 1 ms.
 * Transfers return byte counts or negative errors. send accepts ONE NCI
 * command, excluding the separate wake byte. The optional begin/end pair
 * surrounds only those two writes. begin returns zero on acquisition and
 * releases any resources itself on error. end releases before settling.
 * Each transfer must recheck readiness and time after acquiring the bus.
 * Never wait for an IRQ under the lock. Use a DMA bounce buffer.
 */
struct op8_nci_io {
	void *ctx;
	unsigned long long (*now_ms)(void *ctx);
	int (*ready)(void *ctx);
	int (*irq_high)(void *ctx);
	int (*wait_ms)(void *ctx);
	int (*begin_command)(void *ctx);
	void (*end_command)(void *ctx, int sent);
	int (*wake)(void *ctx); /* Send exactly one zero byte. */
	int (*send)(void *ctx, const unsigned char *data, unsigned int len);
	int (*recv)(void *ctx, unsigned char *data, unsigned int len);
};

/* A callback can report the same errno as the parser. Record the first
 * reason for stopping separately from the return code and wire position.
 */
enum op8_stop_reason {
	OP8_NO_ERROR,
	OP8_SETUP,
	OP8_TIME,
	OP8_NOT_READY,
	OP8_IRQ_INVALID,
	OP8_IRQ_PENDING,
	OP8_IRQ_LOST,
	OP8_TRANSFER,
	OP8_HEADER,
	OP8_BODY,
};

struct op8_nci_window {
	const struct op8_nci_io *io;
	unsigned long long start;
	unsigned long long last;
	enum op8_stop_reason reason;
};

static inline int op8_stop(struct op8_nci_window *w,
			   enum op8_stop_reason reason, int ret)
{
	if (!w->reason)
		w->reason = reason;
	return ret;
}

static inline int op8_time_check(struct op8_nci_window *w)
{
	unsigned long long now = w->io->now_ms(w->io->ctx);

	if (now < w->last)
		return op8_stop(w, OP8_TIME, -EIO);
	w->last = now;
	return now - w->start < 5000 ? 0 : op8_stop(w, OP8_TIME, -ETIMEDOUT);
}

static inline int op8_ready(struct op8_nci_window *w)
{
	int ret = op8_time_check(w);

	if (ret)
		return ret;
	ret = w->io->ready(w->io->ctx);
	if (ret != 1)
		return op8_stop(w, OP8_NOT_READY, ret < 0 ? ret : -EBUSY);
	return op8_time_check(w);
}

/* A single sample, also usable immediately before dispatch with the bus
 * segment locked. Sampling must never poll or sleep under the lock.
 */
static inline int op8_sample(struct op8_nci_window *w, int *high)
{
	int ret = op8_ready(w);

	if (ret)
		return ret;
	*high = w->io->irq_high(w->io->ctx);
	if (*high < 0)
		return op8_stop(w, OP8_IRQ_INVALID, *high);
	if (*high > 1)
		return op8_stop(w, OP8_IRQ_INVALID, -EIO);
	return op8_time_check(w);
}

/* Once the expected level has been seen, a mismatch during acquisition
 * or dispatch is terminal. Never wait for a second assertion here.
 */
static inline int op8_expect(struct op8_nci_window *w, int receive)
{
	int high, ret = op8_sample(w, &high);

	if (ret || high == receive)
		return ret;
	return op8_stop(w, receive ? OP8_IRQ_LOST : OP8_IRQ_PENDING, -EBUSY);
}

/* Consecutive reply frames may share one continuously asserted level.
 * Only wait for a high level at the start of a read.
 */
static inline int op8_wait_irq(struct op8_nci_window *w)
{
	const struct op8_nci_io *io = w->io;
	unsigned long long before;
	int high, ret;

	for (;;) {
		ret = op8_sample(w, &high);
		if (ret || high)
			return ret;
		before = w->last;
		ret = io->wait_ms(io->ctx);
		if (ret)
			return op8_stop(w, OP8_TIME, ret < 0 ? ret : -EIO);
		ret = op8_time_check(w);
		if (ret)
			return ret;
		if (w->last == before)
			return op8_stop(w, OP8_TIME, -EIO);
	}
}

static inline int op8_exact(struct op8_nci_window *w, int count, unsigned int len)
{
	if (count < 0 || (unsigned int)count != len)
		return op8_stop(w, OP8_TRANSFER, count < 0 ? count : -EIO);
	return op8_time_check(w);
}

static inline int op8_command(struct op8_nci_window *w,
			      const unsigned char *cmd, unsigned int len)
{
	int sent = 0, ret = op8_expect(w, 0);

	if (ret)
		return ret;
	if (w->io->begin_command) {
		ret = w->io->begin_command(w->io->ctx);
		if (ret)
			return op8_stop(w, OP8_SETUP, ret < 0 ? ret : -EIO);
	}
	/* Keep the STOP after the wake. Recheck before sending, even
	 * when the adapter excludes competing traffic for both writes.
	 */
	ret = op8_exact(w, w->io->wake(w->io->ctx), 1);
	if (!ret)
		ret = op8_expect(w, 0);
	if (!ret) {
		ret = w->io->send(w->io->ctx, cmd, len);
		sent = ret == (int)len;
	}
	if (w->io->end_command)
		w->io->end_command(w->io->ctx, sent);
	return op8_exact(w, ret, len);
}

/* Check the header before requesting precisely its nonempty payload.
 * The HAL performs two reads. The stock driver checks the interrupt
 * level at the start of each read, without requiring a new edge.
 */
static inline int op8_reply(struct op8_nci_window *w, unsigned char type,
			    unsigned char opcode, unsigned char *body)
{
	const struct op8_nci_io *io = w->io;
	unsigned char header[3];
	int ret = op8_wait_irq(w);

	if (ret)
		return ret;
	ret = op8_exact(w, io->recv(io->ctx, header, 3), 3);
	if (ret)
		return ret;
	if (header[0] != type || header[1] != opcode)
		return op8_stop(w, OP8_HEADER, -EPROTO);
	if ((type == 0x60 && header[2] != 9 && header[2] != 10) ||
	    (type == 0x40 && opcode == 0 && header[2] != 1) ||
	    (type == 0x40 && opcode == 1 && header[2] < 16))
		return op8_stop(w, OP8_HEADER, -EPROTO);
	ret = op8_wait_irq(w);
	if (ret)
		return ret;
	ret = op8_exact(w, io->recv(io->ctx, body, header[2]), header[2]);
	return ret ? ret : header[2];
}

/* NCI v2 CORE_INIT_RSP has a 14-byte prefix, then interface entries
 * consisting of type, extension count and that many extension bytes.
 */
static inline int op8_interfaces(const unsigned char *data, int len)
{
	int pos = 14;
	unsigned int i;

	if (len < 14 || data[0] || !data[13])
		return -EPROTO;
	for (i = 0; i < data[13]; i++) {
		if (len - pos < 2)
			return -EPROTO;
		pos += 2 + data[pos + 1];
	}
	return pos == len ? 0 : -EPROTO;
}

/* Accept only the candidate NXP SN100 reset formats. The disabled OnePlus
 * reference parser counts chip and ROM from the end. Preserve the whole
 * notification so a different valid variant cannot confirm the finish.
 */
struct op8_identity {
	unsigned char len;
	unsigned char body[10];
};

/* The same KEEP_CONFIG exchange is used for startup and for a separately
 * requested protocol reset after initialization. No retries on failure.
 */
static inline int op8_reset_keep(struct op8_nci_window *w,
				 struct op8_identity *id, int finish)
{
	static const unsigned char keep[] = { 0x20, 0, 1, 0 };
	unsigned char data[255];
	int ret;

	ret = op8_command(w, keep, sizeof(keep));
	if (ret)
		return ret;
	ret = op8_reply(w, 0x40, 0, data);
	if (ret < 0)
		return ret;
	if (ret != 1 || data[0])
		return op8_stop(w, OP8_BODY, -EPROTO);
	ret = op8_reply(w, 0x60, 0, data);
	if (ret < 0)
		return ret;
	if ((ret != 9 && ret != 10) || data[0] != 2 || data[1] ||
	    (data[2] >> 4) != 2 || data[3] != 0x04 || data[4] != ret - 5 ||
	    (data[ret - 4] != 0xa3 && data[ret - 4] != 0xa4) || data[ret - 3] != 1)
		return op8_stop(w, OP8_BODY, -EPROTO);
	if (finish) {
		if (id->len != ret || memcmp(id->body, data, ret))
			return op8_stop(w, OP8_BODY, -EPROTO);
	} else {
		id->len = ret;
		memcpy(id->body, data, ret);
	}

	return 0;
}

static inline int op8_nci_start(struct op8_nci_window *w, struct op8_identity *id)
{
	static const unsigned char init[] = { 0x20, 1, 2, 0, 0 };
	const struct op8_nci_io *io = w ? w->io : NULL;
	unsigned char data[255];
	int ret;

	if (!w)
		return -EINVAL;
	w->reason = OP8_NO_ERROR;
	if (!id || !io || !io->now_ms || !io->ready || !io->irq_high ||
	    !!io->begin_command != !!io->end_command ||
	    !io->wait_ms || !io->wake || !io->send || !io->recv)
		return op8_stop(w, OP8_SETUP, -EINVAL);
	w->start = w->last = io->now_ms(io->ctx);
	ret = op8_reset_keep(w, id, 0);
	if (ret)
		return ret;
	w->start = w->last;
	ret = op8_command(w, init, sizeof(init));
	if (ret)
		return ret;
	ret = op8_reply(w, 0x40, 1, data);
	if (ret < 0)
		return ret;
	ret = op8_interfaces(data, ret);
	if (ret)
		return op8_stop(w, OP8_BODY, ret);
	/* Recheck readiness and require idle IRQ within the INIT window.
	 * Leave any unexpected pending frame untouched.
	 */
	return op8_expect(w, 0);
}
#endif
