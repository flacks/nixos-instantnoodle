/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright 2026 Jean Lucas <jean@4ray.co> */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "transaction.h"

struct fake {
	unsigned int adc, usb, main, state, elapsed, calls, writes;
	unsigned int fail_call, partial_write, bad_enable, connect_at, deadline;
	unsigned int restore_failures, restore_attempts, changed_other;
	unsigned int phase_count;
	unsigned int slow_final_read;
};

static int read_reg(void *context, unsigned int address, unsigned int *value)
{
	struct fake *f = context;
	if (++f->calls == f->fail_call)
		return -EIO;
	switch (address) {
	case SENSE_ADC: *value = f->adc; break;
	case SENSE_USB: *value = f->usb; break;
	case SENSE_MAIN: *value = f->main; break;
	case SENSE_STATE: *value = f->state; break;
	default: assert(!"unexpected read address");
	}
	if (address == SENSE_STATE && f->slow_final_read && f->elapsed >= 25000)
		f->elapsed += 6000;
	return 0;
}

static int update_reg(void *context, unsigned int address,
		      unsigned int mask, unsigned int value)
{
	struct fake *f = context;
	assert(address == SENSE_ADC && mask == SENSE_BIT);
	assert(value == 0 || value == SENSE_BIT);
	++f->writes;
	++f->calls;
	if (!value) {
		++f->restore_attempts;
		if (f->restore_attempts <= f->restore_failures)
			return -EIO;
	}
	if (f->calls == f->fail_call) {
		if (f->partial_write)
			f->adc = (f->adc & ~mask) | value;
		return -EIO;
	}
	if (value && f->bad_enable)
		return 0;
	f->adc = (f->adc & ~mask) | value;
	return 0;
}

static int wait_ms(void *context, unsigned int ms)
{
	struct fake *f = context;
	f->elapsed += ms;
	if (f->connect_at && f->elapsed >= f->connect_at)
		f->usb = 0x10;
	if (f->changed_other && f->elapsed >= 7000)
		f->adc &= ~0x02u;
	return f->elapsed >= f->deadline ? -ETIMEDOUT : 0;
}

static void phase(void *context, const char *name, unsigned int value)
{
	struct fake *f = context;
	assert(!strcmp(name, "baseline") || !strcmp(name, "enabled") ||
	       !strcmp(name, "restored"));
	if (!strcmp(name, "enabled"))
		assert(value & SENSE_BIT);
	if (!strcmp(name, "restored"))
		assert(!(value & SENSE_BIT));
	++f->phase_count;
}

static const struct sense_ops ops = {
	.read = read_reg, .update = update_reg, .wait = wait_ms, .phase = phase,
};

static struct fake fresh(void)
{
	return (struct fake) { .adc = 0xbf, .state = 7, .deadline = 30000 };
}

int main(void)
{
	struct sense_result r;
	struct fake f = fresh();
	unsigned int success_calls;
	int rc;

	assert(sense_run(&ops, &f, &r) == 0);
	assert(f.adc == 0xbf && f.elapsed == 25000 && f.writes == 2);
	assert(!r.owned && r.restored && r.forward_writes == 1 && r.inverse_writes == 1);
	assert(f.phase_count == 3);
	success_calls = f.calls;

	f = fresh(); f.usb = 0x10;
	assert(sense_run(&ops, &f, &r) == -EBUSY && !f.writes);
	f = fresh(); f.main = 1;
	assert(sense_run(&ops, &f, &r) == -EBUSY && !f.writes);
	f = fresh(); f.state = 3;
	assert(sense_run(&ops, &f, &r) == -EBUSY && !f.writes);
	f = fresh(); f.adc |= SENSE_BIT;
	assert(sense_run(&ops, &f, &r) == -EALREADY && !f.writes);

	/* Every single I/O failure must leave the original owned bit restored. */
	for (unsigned int fail = 1; fail <= success_calls; ++fail) {
		for (unsigned int partial = 0; partial < 2; ++partial) {
			f = fresh(); f.fail_call = fail; f.partial_write = partial;
			rc = sense_run(&ops, &f, &r);
			assert(f.adc == 0xbf && !r.owned);
			assert(r.forward_writes <= 1 && r.inverse_writes <= 2);
			assert(f.writes <= 3);
			(void)rc;
		}
	}
	f = fresh(); f.bad_enable = 1;
	assert(sense_run(&ops, &f, &r) == -EUCLEAN && r.restored && f.adc == 0xbf);
	f = fresh(); f.connect_at = 9000;
	assert(sense_run(&ops, &f, &r) == -EBUSY && r.restored && f.adc == 0xbf);
	f = fresh(); f.deadline = 9000;
	assert(sense_run(&ops, &f, &r) == -ETIMEDOUT && r.restored && f.adc == 0xbf);
	f = fresh(); f.restore_failures = 1;
	assert(sense_run(&ops, &f, &r) == 0 && r.restored && f.restore_attempts == 2);
	f = fresh(); f.restore_failures = 2;
	assert(sense_run(&ops, &f, &r) < 0 && !r.restored && r.owned);
	assert(f.adc == 0xff && f.restore_attempts == 2 && f.writes == 3);
	f = fresh(); f.changed_other = 1;
	assert(sense_run(&ops, &f, &r) == 0 && r.restored);
	assert(f.adc == (0xbf & ~0x02u));
	f = fresh(); f.slow_final_read = 1;
	assert(sense_run(&ops, &f, &r) == -ETIMEDOUT && r.restored);
	printf("PASS: A/B/A, admission, %u injected I/O failures, partial writes, "
	       "abort, deadline and bounded restoration\n", success_calls * 2);
	return 0;
}
