/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static time_t seconds = 1790320000;
static int clock_error;
static unsigned calls;
static int test_clock_gettime(clockid_t clock, struct timespec *value)
{
	assert(clock == CLOCK_REALTIME);
	calls++;
	if (clock_error) {
		errno = EIO;
		return -1;
	}
	*value = (struct timespec){ .tv_sec = seconds, .tv_nsec = 987654321 };
	return 0;
}

#define clock_gettime test_clock_gettime
#include "utc.c"

static uint32_t read32(const unsigned char *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void request(unsigned char *buffer)
{
	memset(buffer, 0xa5, 32);
	buffer[0] = 2;
	buffer[1] = 3;
	buffer[2] = buffer[3] = 0;
}

int main(void)
{
	unsigned char allocation[34], original[34];
	unsigned char *buffer = allocation + 1; /* Unaligned protocol input. */
	(void)test_clock_gettime;
	assert(qs_utc_service.id == 11 && qs_utc_service.buffer_size == 20480);
	for (size_t size = 0; size < 16; size++) {
		memset(allocation, 0x5a, sizeof(allocation));
		request(buffer);
		memcpy(original, allocation, sizeof(original));
		assert(qs_utc_service.dispatch(NULL, buffer, size) < 0 && !calls);
		assert(!memcmp(original, allocation, sizeof(original)));
	}
	assert(qs_utc_service.dispatch(NULL, NULL, 16) < 0 && !calls);
	request(buffer);
	buffer[0] = 1;
	memcpy(original, allocation, sizeof(original));
	assert(qs_utc_service.dispatch(NULL, buffer, 32) < 0 && !calls);
	assert(!memcmp(original, allocation, sizeof(original)));
	for (unsigned fault = 0; fault < 6; fault++) {
		seconds = fault == 1   ? 0
			  : fault == 2 ? UINT64_C(0x100000000)
			  : fault == 3 ? UINT32_MAX
			  : fault == 4 ? UINT32_MAX - 1
				       : 1790320000;
		clock_error = fault == 5;
		request(buffer);
		memcpy(original, allocation, sizeof(original));
		assert(!qs_utc_service.dispatch(NULL, buffer, 32));
		assert(calls == fault + 1);
		assert(!read32(buffer) && !read32(buffer + 8));
		bool valid = fault == 0 || fault == 4;
		assert(read32(buffer + 4) == (valid ? (uint32_t)seconds : 0));
		assert(read32(buffer + 12) == (valid ? 0 : UINT32_MAX));
		assert(allocation[0] == original[0]);
		assert(!memcmp(buffer + 16, original + 17, sizeof(allocation) - 17));
	}
	puts("UTC listener framing, clock failure, range and buffer-bound tests passed");
	return 0;
}
