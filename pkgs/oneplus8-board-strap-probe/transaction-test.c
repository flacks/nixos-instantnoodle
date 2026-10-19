// SPDX-License-Identifier: GPL-2.0
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "transaction.h"

struct fixture {
	unsigned char regs[256];
	unsigned int operations, fail_at, mismatch_at, waits;
};

static int test_read(void *context, unsigned int offset, unsigned char *value)
{
	struct fixture *f = context;

	f->operations++;
	if (f->operations == f->fail_at)
		return -EIO;
	*value = f->regs[offset];
	if (f->operations == f->mismatch_at)
		*value ^= 1;
	return 0;
}

static int test_write(void *context, unsigned int offset, unsigned char value)
{
	struct fixture *f = context;

	assert(offset == 0x41 || offset == 0x42);
	f->operations++;
	f->regs[offset] = value; /* Failed bus writes may still have changed hardware. */
	return f->operations == f->fail_at ? -EIO : 0;
}

static void test_wait(void *context)
{
	struct fixture *f = context;

	assert(f->regs[0x41] == 0 && f->regs[0x42] == 0);
	f->waits++;
}

static void run(unsigned int fail_at, unsigned int mismatch_at, unsigned char status)
{
	struct fixture f = { .fail_at = fail_at, .mismatch_at = mismatch_at };
	struct board_strap_io io = {
		.context = &f, .read = test_read, .write = test_write, .wait = test_wait,
	};
	struct board_strap_result result;
	int ret;

	f.regs[0x42] = 5;
	f.regs[0x08] = status;
	ret = board_strap_sample(&io, &result);
	assert(f.regs[0x41] == 0 && f.regs[0x42] == 5);
	assert((ret == 0) == (!fail_at && !mismatch_at));
	if (!fail_at && !mismatch_at)
		assert(result.status == status && f.waits == 1 && f.operations == 9);
	if (fail_at >= 6 || mismatch_at)
		assert(result.restore_error == -EIO);
}

int main(void)
{
	struct fixture f = { 0 };
	struct board_strap_result result;
	struct board_strap_io io = {
		.context = &f, .read = test_read, .write = test_write, .wait = test_wait,
	};
	unsigned int i;

	run(0, 0, 0x80);
	run(0, 0, 0x81);
	for (i = 1; i <= 9; i++)
		run(i, 0, 0x81);
	run(0, 8, 0x81);
	run(0, 9, 0x81);
	f.regs[0x41] = 1;
	f.regs[0x42] = 5;
	assert(board_strap_sample(&io, &result) == -EBUSY && f.operations == 2);
	f.regs[0x41] = 0;
	f.regs[0x42] = 4;
	f.operations = 0;
	assert(board_strap_sample(&io, &result) == -EBUSY && f.operations == 2);
	puts("board strap transaction: 15 cases passed");
	return 0;
}
