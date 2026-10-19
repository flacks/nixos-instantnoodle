/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include "rpmb.h"

static int test_ioctl(int fd, unsigned long op, ...);
static ssize_t test_getrandom(void *data, size_t size, unsigned flags);
#define ioctl test_ioctl
#define getrandom test_getrandom
#include "rpmb.c"
#undef ioctl
#undef getrandom

static unsigned int calls, fail_at, failure, out_frames, reads, writes, result_requests;
static unsigned char sent[QS_RPMB_BUFFER_SIZE];
static size_t sent_size;
static unsigned int last_kind, malformed, response_error;

static ssize_t test_getrandom(void *data, size_t size, unsigned flags)
{
	assert(flags == GRND_NONBLOCK && size == 16);
	memset(data, 0x93, size);
	return size;
}

static int test_ioctl(int fd, unsigned long op, ...)
{
	va_list args;
	struct sg_io_v4 *io;
	unsigned char *cdb, *data;
	unsigned int size;

	assert(fd == 7 && op == 0x2285);
	va_start(args, op);
	io = va_arg(args, struct sg_io_v4 *);
	va_end(args);
	cdb = (void *)(uintptr_t)io->request;
	assert(io->guard == 'Q' && !io->protocol && !io->subprotocol && io->timeout == 3000);
	assert(io->request_len == 12 && io->max_response_len == 64);
	assert(cdb[1] == 0xec && cdb[2] == 0 && cdb[3] == 1);
	assert(!cdb[4] && !cdb[5] && !cdb[10] && !cdb[11]);
	size = (unsigned int)cdb[6] << 24 | (unsigned int)cdb[7] << 16 | (unsigned int)cdb[8] << 8 |
	       cdb[9];
	assert(size && size <= sizeof(sent) && !(size % FRAME));
	calls++;
	if (calls == fail_at) {
		if (failure == 1) {
			errno = EINTR;
			return -1;
		}
		if (failure == 2)
			io->din_resid = 1;
		else if (failure == 3)
			io->transport_status = 1;
		else if (failure == 5)
			io->response_len = 65;
		else if (failure == 6)
			io->info = 1;
		else if (failure == 4) {
			unsigned char *sense = (void *)(uintptr_t)io->response;

			io->device_status = 2;
			io->driver_status = 8;
			io->response_len = 18;
			sense[0] = 0x70;
			sense[2] = 6;
			sense[12] = 0x29;
		} else
			io->device_status = 2;
		return 0;
	}
	if (cdb[0] == 0xb5) {
		assert(io->dout_xfer_len == size && !io->din_xfer_len);
		data = (void *)(uintptr_t)io->dout_xferp;
		unsigned int kind = be16(data + 510);

		assert(kind >= COUNTER && kind <= READ_RESULT);
		if (kind == READ_RESULT) {
			assert(size == FRAME && last_kind == WRITE_DATA);
			for (unsigned int i = 0; i < FRAME - 1; i++)
				assert(!data[i]);
			result_requests++;
		} else {
			last_kind = kind;
			sent_size = size;
			memcpy(sent, data, size);
			out_frames += size / FRAME;
			if (kind == WRITE_DATA)
				writes++;
		}
	} else {
		assert(cdb[0] == 0xa2 && io->din_xfer_len == size && !io->dout_xfer_len);
		data = (void *)(uintptr_t)io->din_xferp;
		memset(data, 0, size);
		reads++;
		for (unsigned int i = 0; i < size / FRAME; i++) {
			unsigned char *frame = data + i * FRAME;

			memcpy(frame + 484, sent + 484, 16);
			frame[510] = last_kind;
			frame[509] = response_error;
		}
		if (malformed == 1)
			data[size - 2] ^= 1;
		if (malformed == 2)
			data[size - FRAME + 484] ^= 1;
	}
	return 0;
}

static struct qs_rpmb device(void)
{
	calls = fail_at = failure = out_frames = reads = writes = result_requests = 0;
	last_kind = malformed = response_error = 0;
	sent_size = 0;
	memset(sent, 0, sizeof(sent));
	return (struct qs_rpmb){ .fd = 7, .sectors = 32768, .frames_per_transfer = 64 };
}

static void packet(unsigned char *p, unsigned int command, unsigned int total, unsigned int batch,
		   unsigned int kind)
{
	unsigned int input_frames = command == RPMB_READ ? (total + batch - 1) / batch : total;

	memset(p, 0, QS_RPMB_BUFFER_SIZE);
	put32(p, command);
	put32(p + 4, total);
	put32(p + 8, input_frames * FRAME);
	put32(p + 12, HEADER);
	put32(p + 16, 2);
	put32(p + 20, batch);
	for (unsigned int i = 0; i < input_frames; i++) {
		unsigned char *frame = p + HEADER + i * FRAME;
		unsigned int remaining = total - (command == RPMB_READ ? i * batch : i);

		frame[511] = kind;
		memset(frame + 484, 0x93, 16);
		if (kind != COUNTER) {
			frame[505] = 8 + (command == RPMB_READ ? i * batch : i / batch * batch);
			frame[507] = command == RPMB_READ && remaining < batch ? remaining : batch;
		}
		if (kind == WRITE_DATA) {
			memset(frame + 228, 0x34 + i, 256);
			memset(frame + 196, 0xaa + i, 32);
		}
	}
}

int main(void)
{
	unsigned char p[QS_RPMB_BUFFER_SIZE], original[QS_RPMB_BUFFER_SIZE];
	struct qs_rpmb d;

	for (unsigned int version = 0; version < 4; version++) {
		d = device();
		memset(p, 0xcc, sizeof(p));
		put32(p, RPMB_INIT);
		put32(p + 4, version);
		assert(!qs_rpmb_dispatch(&d, p, sizeof(p)) && !calls);
		assert(get32(p) == RPMB_INIT && get32(p + 4) == (version > 1 ? 2 : 1));
		if (version) {
			assert(!get32(p + 8) && get32(p + 12) == 32768 && get32(p + 16) == 64);
			assert(get32(p + 20) == (version > 1 ? 9 : 0));
		} else
			assert((int32_t)get32(p + 8) == -1 && !get32(p + 12) && !get32(p + 16));
	}
	d = device();
	memset(p, 0, sizeof(p));
	put32(p, RPMB_PARTITIONS);
	put32(p + 4, 0x200);
	assert(!qs_rpmb_dispatch(&d, p, sizeof(p)) && !calls);
	assert(get32(p) == RPMB_PARTITIONS && get32(p + 4) == UINT32_MAX && !get32(p + 8) &&
	       get32(p + 12) == 16);
	d = device();
	assert(!check_counter(&d) && calls == 2 && !d.failed);
	d = device();
	fail_at = 1;
	failure = 4;
	assert(!check_counter(&d) && calls == 3 && !d.failed);
	d = device();
	packet(p, RPMB_READ, 1, 64, COUNTER);
	assert(!qs_rpmb_dispatch(&d, p, sizeof(p)) && calls == 2 && !d.failed);
	assert(!get32(p + 4) && get32(p + 8) == FRAME && get32(p + 12) == RESPONSE);
	assert(get32(p + 16) == 2 && be16(p + RESPONSE + 510) == 0x200);
	d = device();
	packet(p, RPMB_READ, 48, 64, READ_DATA);
	assert(!qs_rpmb_dispatch(&d, p, sizeof(p)) && calls == 2 && reads == 1);
	assert(get32(p + 8) == 48 * FRAME && !get32(p + 4));
	d = device();
	d.frames_per_transfer = 2;
	packet(p, RPMB_READ, 5, 2, READ_DATA);
	assert(!qs_rpmb_dispatch(&d, p, sizeof(p)) && calls == 6 && reads == 3);
	assert(get32(p + 8) == 5 * FRAME && !get32(p + 4));
	d = device();
	d.frames_per_transfer = 2;
	packet(p, RPMB_READ, 5, 2, READ_DATA);
	response_error = 4;
	assert(!qs_rpmb_dispatch(&d, p, sizeof(p)) && calls == 2 && reads == 1);
	assert(get32(p + 8) == 2 * FRAME && p[RESPONSE + FRAME + 509] == 4);
	d = device();
	packet(p, RPMB_WRITE, 4, 2, WRITE_DATA);
	memcpy(original, p, sizeof(p));
	assert(!qs_rpmb_dispatch(&d, p, sizeof(p)) && calls == 6);
	assert(writes == 2 && result_requests == 2 && reads == 2 && out_frames == 4);
	assert(sent_size == 2 * FRAME && !memcmp(sent, original + HEADER + 2 * FRAME, sent_size));
	assert(get32(p + 8) == FRAME && !get32(p + 4) && be16(p + RESPONSE + 510) == 0x300);
	/* Validate the entire input before any authenticated write can be submitted. */
	for (unsigned int problem = 0; problem < 10; problem++) {
		d = device();
		packet(p, RPMB_WRITE, 4, 2, WRITE_DATA);
		switch (problem) {
		case 0:
			p[HEADER + 3 * FRAME + 511] = 1;
			break; /* Key programming. */
		case 1:
			put32(p + 8, 1);
			break;
		case 2:
			put32(p + 12, UINT32_MAX);
			break;
		case 3:
			put32(p + 12, RESPONSE);
			break;
		case 4:
			put32(p + 20, 0);
			break;
		case 5:
			put32(p + 20, 65);
			break;
		case 6:
			put32(p + 4, 3);
			break;
		case 7:
			p[HEADER + FRAME + 500] = 1;
			break; /* Batch counter mismatch. */
		case 8:
			p[HEADER + 507] = 1;
			break;
		case 9:
			p[HEADER + 504] = p[HEADER + 505] = 0xff;
			break;
		}
		assert(!qs_rpmb_dispatch(&d, p, sizeof(p)) && !calls && !d.failed);
		assert((int32_t)get32(p + 4) == -EINVAL && !get32(p + 8));
	}
	for (unsigned int op = 1; op <= 3; op++) {
		for (unsigned int error = 0; error < 7; error++) {
			d = device();
			packet(p, RPMB_WRITE, 2, 2, WRITE_DATA);
			fail_at = op;
			failure = error;
			assert(qs_rpmb_dispatch(&d, p, sizeof(p)) == -1 && calls == op && d.failed);
			assert(!get32(p + 8));
			assert(qs_rpmb_dispatch(&d, p, sizeof(p)) == -1 && calls == op);
		}
	}
	/* Unit Attention is retried only by the explicit startup counter probe. */
	d = device();
	packet(p, RPMB_READ, 1, 64, COUNTER);
	fail_at = 1;
	failure = 4;
	assert(qs_rpmb_dispatch(&d, p, sizeof(p)) == -1 && calls == 1 && d.failed);
	for (unsigned int error = 1; error <= 2; error++) {
		d = device();
		packet(p, RPMB_READ, 1, 64, COUNTER);
		malformed = error;
		assert(qs_rpmb_dispatch(&d, p, sizeof(p)) == -1 && d.failed && calls == 2);
	}
	d = device();
	packet(p, RPMB_WRITE, 4, 2, WRITE_DATA);
	response_error = 3;
	assert(!qs_rpmb_dispatch(&d, p, sizeof(p)) && !d.failed && calls == 3);
	assert(!get32(p + 4) && p[RESPONSE + 509] == 3); /* Actual device error, unchanged. */
	d = device();
	assert(qs_rpmb_dispatch(&d, p, 39) == -1 && !calls);
	assert(qs_rpmb_dispatch(NULL, p, sizeof(p)) == -1 && !calls);
	assert(qs_rpmb_dispatch(&d, NULL, sizeof(p)) == -1 && !calls);
	puts("RPMB listener packets, batch preservation, bounds and uncertain-completion tests passed");
	return 0;
}
