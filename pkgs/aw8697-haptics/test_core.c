/* Exercise the actual register engine with failed transfers and a stuck motor. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "core.h"

struct fake {
	unsigned char reg[128];
	int calls, fail_at, failed, go_count, go_after_error;
	bool reset, stuck;
	unsigned int drive, overdrive;
};

static int transfer(struct fake *f)
{
	f->calls++;
	if (f->calls == f->fail_at) {
		f->failed = 1;
		return -EIO;
	}
	return 0;
}

static int read_reg(void *data, unsigned int reg, unsigned int *value)
{
	struct fake *f = data;
	int error = transfer(f);
	if (error)
		return error;
	*value = reg == 0x46 && f->stuck ? 1 : f->reg[reg];
	return 0;
}

static int write_reg(void *data, unsigned int reg, unsigned int value)
{
	struct fake *f = data;
	int error = transfer(f);
	if (error)
		return error;
	if (reg == 0x05 && value & 1) {
		f->go_count++;
		f->go_after_error += f->failed;
	}
	if (reg == 0x7b)
		f->drive = value;
	if (reg == 0x7c)
		f->overdrive = value;
	f->reg[reg] = value;
	return 0;
}

static void reset(void *data, bool asserted)
{
	struct fake *f = data;
	f->reset = asserted;
	if (asserted)
		f->reg[0x05] = 0;
}

static void delay(void *data, unsigned int ms) { (void)data; (void)ms; }

static struct aw8697_io io_for(struct fake *f)
{
	return (struct aw8697_io){ f, read_reg, write_reg, reset, delay };
}

/* Sweep the full FF_RUMBLE domain through the production register writes.
 * Zero is a stop, never a request to run at the minimum drive. */
static void check_levels(const struct aw8697_profile *profile)
{
	struct fake f = { .reg = { [0] = 0x97 } };
	struct aw8697_io io = io_for(&f);
	unsigned int previous = 0;

	assert(aw8697_initialize(&io) == 0);
	for (unsigned int magnitude = 1; magnitude <= 65535; magnitude++) {
		assert(aw8697_start(&io, profile, magnitude) == 0);
		assert(f.drive > 0 && f.drive >= previous && f.drive <= previous + 1);
		assert(f.drive == f.overdrive && f.drive <= profile->drive);
		if (magnitude == 29491 || magnitude == 49152)
			assert(f.drive == (magnitude == 29491 ? 25 : 41));
		assert(f.go_count == (int)magnitude && !f.reset);
		previous = f.drive;
		assert(aw8697_stop(&io) == 0);
	}
	assert(previous == profile->drive);
}

int main(void)
{
	struct aw8697_profile profile = { .frequency_hz = 170, .drive = 54, .overdrive = 54 };
	struct fake f = { .reg = { [0] = 0x97 } };
	struct aw8697_io io = io_for(&f);
	int count, n;
	check_levels(&profile);
	assert(aw8697_initialize(&io) == 0);
	assert(aw8697_start(&io, &profile, 0x3000) == 0);
	assert(f.go_count == 1 && !f.reset);
	assert(f.drive == 11 && f.overdrive == 11);
	count = f.calls;
	assert(aw8697_stop(&io) == 0);
	assert(!(f.reg[5] & 1) && (f.reg[4] & 1));
	for (n = 1; n <= count; n++) {
		memset(&f, 0, sizeof(f));
		f.reg[0] = 0x97;
		f.fail_at = n;
		int error = aw8697_initialize(&io);
		if (!error)
			error = aw8697_start(&io, &profile, 0x3000);
		assert(error < 0 && f.failed && f.reset);
		assert(f.go_after_error == 0);
	}
	for (n = 1; n <= 5; n++) {
		memset(&f, 0, sizeof(f));
		f.fail_at = n;
		assert(aw8697_stop(&io) < 0);
		assert(f.reset && !f.go_count);
	}
	memset(&f, 0, sizeof(f));
	f.stuck = true;
	assert(aw8697_stop(&io) == -ETIMEDOUT && f.reset);
	memset(&f, 0, sizeof(f));
	f.reg[0] = 0x95;
	assert(aw8697_initialize(&io) == -ENODEV && f.reset && !f.go_count);
	memset(&f, 0, sizeof(f));
	assert(aw8697_start(&io, &profile, 0) == -EINVAL && !f.go_count);
	puts("Register engine: drive scaling, every transfer failure, stop failure, stuck state and wrong chip passed");
	return 0;
}
