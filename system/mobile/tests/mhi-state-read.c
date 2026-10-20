/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
#define __iomem
#define __must_check
#define U32_MAX UINT32_MAX
#define GENMASK(h, l) ((~0U << (l)) & (~0U >> (31 - (h))))
#define __ffs(x) __builtin_ctz(x)
#define MHISTATUS 0x48
#define MHISTATUS_MHISTATE_MASK GENMASK(15, 8)
enum mhi_state {
	MHI_STATE_RESET = 0,
	MHI_STATE_READY = 1,
	MHI_STATE_M0 = 2,
	MHI_STATE_M3 = 5,
	MHI_STATE_SYS_ERR = 0xff,
	MHI_STATE_MAX,
};
struct mhi_controller {
	void *regs;
	int (*read_reg)(struct mhi_controller *, void *, u32 *);
};
static u32 raw, offset;
static int reads, read_error;
static int read_reg(struct mhi_controller *c, void *addr, u32 *out)
{
	assert(addr == c->regs + offset);
	reads++;
	if (read_error)
		return read_error; /* Out parameter deliberately untouched on error. */
	*out = raw;
	return 0;
}

/* REAL READERS */

int main(int argc, char **argv)
{
	unsigned char registers[256];
	struct mhi_controller c = { .regs = registers, .read_reg = read_reg };
	enum mhi_state expected;
	const char *name;
	u32 value = 0;

	assert(argc == 2);
	name = argv[1];
	offset = MHISTATUS;
	if (!strcmp(name, "other-register")) {
		offset = 0x80;
		raw = U32_MAX;
		assert(mhi_read_reg(&c, c.regs, offset, &value) == 0);
		assert(value == U32_MAX);
	} else {
		expected = MHI_STATE_M3;
		raw = 0x00000501;
		if (!strcmp(name, "reset")) { raw = 0; expected = MHI_STATE_RESET; }
		if (!strcmp(name, "ready")) { raw = 0x101; expected = MHI_STATE_READY; }
		if (!strcmp(name, "m0")) { raw = 0x201; expected = MHI_STATE_M0; }
		if (!strcmp(name, "sys-err")) { raw = 0xff01; expected = MHI_STATE_SYS_ERR; }
		if (!strcmp(name, "sys-err-status")) { raw = 0xff05; expected = MHI_STATE_SYS_ERR; }
		if (!strcmp(name, "inaccessible")) { raw = U32_MAX; expected = MHI_STATE_MAX; }
		if (!strcmp(name, "read-error")) { read_error = -EIO; expected = MHI_STATE_MAX; }
		assert(mhi_get_mhi_state(&c) == expected);
	}
	assert(reads == 1);
	printf("PASS: %s\n", name);
	return 0;
}
