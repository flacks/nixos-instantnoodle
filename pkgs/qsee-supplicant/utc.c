/* SPDX-License-Identifier: BSD-2-Clause */
#include "qsee_supplicant.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static void put32(unsigned char *p, uint32_t value)
{
	for (unsigned int i = 0; i < 4; i++)
		p[i] = value >> (8 * i);
}

static int utc_dispatch(struct qs_store *store, void *buffer, size_t size)
{
	unsigned char *p = buffer;
	struct timespec now;
	bool valid;

	(void)store;
	/* Stock libdrmtime listener 11, request 0x302, 16-byte reply.
	 * This is ordinary wall-clock metadata, not trusted authentication time.
	 */
	if (!p || size < 16)
		return -EINVAL;
	if (p[0] != 2 || p[1] != 3 || p[2] || p[3])
		return -ENOSYS;
	valid = !clock_gettime(CLOCK_REALTIME, &now) && now.tv_sec >= 1577836800 &&
		now.tv_sec < UINT32_MAX;
	memset(p, 0, 16);
	if (valid)
		put32(p + 4, now.tv_sec); /* Stock response has whole-second precision. */
	else
		put32(p + 12, UINT32_MAX);
	fprintf(stderr, "event=utc_time valid=%u\n", valid);
	return 0; /* A clock failure is represented in the protocol response. */
}

const struct qs_service qs_utc_service = { 11, 20 * 1024, utc_dispatch, NULL };
