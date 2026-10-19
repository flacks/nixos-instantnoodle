// SPDX-License-Identifier: GPL-2.0
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "transaction.h"

#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))

struct fake_adc {
	unsigned char registers[0x100];
	unsigned int operation;
	unsigned int fail_at;
	unsigned int requests;
	unsigned int writes;
	int wait_error;
	int mismatch;
};

static int fake_read(void *context, unsigned int offset, unsigned char *buf,
		     unsigned int count)
{
	struct fake_adc *fake = context;

	if (++fake->operation == fake->fail_at)
		return -EIO;
	assert(offset + count <= sizeof(fake->registers));
	memcpy(buf, fake->registers + offset, count);
	if (offset == 0x42 && fake->operation > 2 && fake->mismatch)
		buf[0] ^= 1;
	return 0;
}

static int fake_write(void *context, unsigned int offset,
		      const unsigned char *buf, unsigned int count)
{
	struct fake_adc *fake = context;

	fake->operation++;
	fake->writes++;
	assert(offset + count <= sizeof(fake->registers));
	if (offset == 0x42 && count == 6) {
		assert(!memcmp(buf, (unsigned char[]) {
			0x28, 0x80, 0x52, 0x00, 0x80, 0x80 }, 6));
		fake->requests++;
	} else {
		/* Restoration must never touch the trigger register. */
		assert(offset + count <= 0x47);
	}
	if (fake->operation == fake->fail_at) {
		/* A transport error may still have modified the first byte. */
		fake->registers[offset] = buf[0];
		return -EIO;
	}
	memcpy(fake->registers + offset, buf, count);
	return 0;
}

static int fake_wait(void *context)
{
	struct fake_adc *fake = context;

	if (++fake->operation == fake->fail_at)
		return -EIO;
	return fake->wait_error;
}

static void prepare(struct fake_adc *fake, unsigned int raw)
{
	memset(fake, 0, sizeof(*fake));
	memcpy(fake->registers + 0x42,
	       (unsigned char[]) { 0x51, 0x83, 0x06, 0x02, 0x80 }, 5);
	fake->registers[0x08] = 1;
	fake->registers[0x50] = raw & 0xff;
	fake->registers[0x51] = raw >> 8;
}

static int run(struct fake_adc *fake, struct board_adc_result *result)
{
	struct board_adc_io io = {
		.context = fake,
		.read = fake_read,
		.write = fake_write,
		.wait = fake_wait,
	};

	return board_adc_sample(&io, 0x52, result);
}

static void restored(const struct fake_adc *fake)
{
	assert(!memcmp(fake->registers + 0x42,
		       (unsigned char[]) { 0x51, 0x83, 0x06, 0x02, 0x80 }, 5));
	assert(fake->requests == 1);
}

int main(void)
{
	const unsigned int codes[] = { 0, 4624, 9248, 15413, 21579, 28900, 0x8001 };
	struct board_adc_result result;
	struct fake_adc fake;
	unsigned int index;
	int ret;

	for (index = 0; index < ARRAY_SIZE(codes); index++) {
		prepare(&fake, codes[index]);
		assert(!run(&fake, &result));
		restored(&fake);
		assert(!result.restore_error);
		if (codes[index] == 28900)
			assert(result.microvolts == 1875000 && result.millivolts == 1875);
		if (codes[index] == 0x8001)
			assert(!result.raw && !result.microvolts);
	}
	for (index = 1; index <= 9; index++) {
		prepare(&fake, 28900);
		fake.fail_at = index;
		ret = run(&fake, &result);
		assert(ret == -EIO);
		if (index < 3) {
			assert(!fake.writes && !fake.requests);
		} else if (index <= 5) {
			restored(&fake);
			assert(!result.restore_error);
		} else {
			assert(result.restore_error == -EIO);
			assert(fake.requests == 1);
		}
	}
	prepare(&fake, 28900);
	fake.wait_error = -ETIMEDOUT;
	assert(run(&fake, &result) == -ETIMEDOUT);
	restored(&fake);
	prepare(&fake, 0x8000);
	assert(run(&fake, &result) == -EINVAL);
	restored(&fake);
	prepare(&fake, 28900);
	fake.registers[0x08] = 2;
	assert(run(&fake, &result) == -EBUSY && !fake.writes);
	prepare(&fake, 28900);
	fake.mismatch = 1;
	assert(run(&fake, &result) == -EIO && result.restore_error == -EIO);
	puts("20 transaction cases passed: conversion, partial-write failure, timeout, restoration, no trigger replay");
	return 0;
}
