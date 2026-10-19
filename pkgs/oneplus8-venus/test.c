/* SPDX-License-Identifier: GPL-2.0-only */
/* Fault injection around the actual upstream reservation functions. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

typedef uint64_t dma_addr_t;
typedef uint64_t u64;
struct device { unsigned long bus_dma_limit; };
struct dma_iova_state { dma_addr_t addr; size_t __size; };

#define BITS_PER_TYPE(t) (sizeof(t) * 8)
#define GFP_KERNEL 0
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define PAGE_SIZE page_size

static unsigned long page_size;
static struct dma_iova_state *managed;
static unsigned int calls, allocations, frees, fail_at, corrupt_at;
static bool fail_heap, wrong_size;
static uint64_t next_end;
static bool live[65];

static unsigned int fls64(uint64_t n)
{
	assert(n);
	return 64 - __builtin_clzll(n);
}

static void *devm_kcalloc(struct device *dev, size_t n, size_t size, int flags)
{
	(void)dev;
	(void)flags;
	if (fail_heap)
		return NULL;
	managed = calloc(n, size);
	assert(managed);
	return managed;
}

static size_t dma_iova_size(struct dma_iova_state *s)
{
	return s->__size;
}

static bool dma_iova_try_alloc(struct device *dev, struct dma_iova_state *s,
			       uint64_t phys, size_t size)
{
	unsigned int i = s - managed;

	assert(i < 65 && !live[i]);
	assert(phys == 0);
	assert(dev->bus_dma_limit == 0x25800000 - 1);
	assert(size && !(size & (size - 1)) && size >= page_size);
	assert(next_end % size == 0);
	if (++calls == fail_at)
		return false;
	s->addr = next_end - size;
	s->__size = size;
	next_end -= size;
	live[i] = true;
	allocations++;
	if (calls == corrupt_at) {
		if (wrong_size)
			s->__size += page_size;
		else
			s->addr -= page_size;
	}
	return true;
}

static void dma_iova_free(struct device *dev, struct dma_iova_state *s)
{
	unsigned int i = s - managed;

	(void)dev;
	assert(i < 65 && live[i]);
	live[i] = false;
	frees++;
}

#include "reservation.inc"

static unsigned int run(unsigned long limit, bool success)
{
	struct dma_iova_state *state = NULL;
	struct device dev = { .bus_dma_limit = limit };
	int ret;

	calls = allocations = frees = 0;
	next_end = 0x25800000;
	ret = venus_reserve_iova_region(&dev, &state, 0, 0x25800000);
	assert(dev.bus_dma_limit == limit);
	if (success) {
		assert(ret == 0 && state == managed && !frees);
		assert(next_end == page_size);
		venus_unreserve_iova_region(&dev, state);
	} else {
		assert(ret == -ENOMEM && !state);
	}
	assert(allocations == frees);
	for (unsigned int i = 0; i < 65; i++)
		assert(!live[i]);
	free(managed);
	managed = NULL;
	return calls;
}

int main(void)
{
	unsigned int cases = 0;
	const unsigned long limits[] = { 0, 0xffffffff, 0xdfffffff };

	for (page_size = 4096; page_size <= 65536; page_size *= 4) {
		for (unsigned int l = 0; l < 3; l++) {
			unsigned int count = run(limits[l], true);

			cases++;
			fail_heap = true;
			run(limits[l], false);
			fail_heap = false;
			cases++;
			for (unsigned int i = 1; i <= count; i++) {
				fail_at = i;
				run(limits[l], false);
				fail_at = 0;
				corrupt_at = i;
				wrong_size = false;
				run(limits[l], false);
				wrong_size = true;
				run(limits[l], false);
				corrupt_at = 0;
				cases += 3;
			}
		}
	}
	printf("PASS: %u reservation, allocation-failure and mismatch cases\n", cases);
	return 0;
}
