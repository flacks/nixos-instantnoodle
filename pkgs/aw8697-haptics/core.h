/* SPDX-License-Identifier: GPL-2.0-only */
/* Continuous-mode AW8697 register engine; no RAM, trigger or calibration mode.
 * Register meanings follow OnePlus cad09e061ef6cf689a4a1e54d27562e0f042236a,
 * drivers/oneplus/vibrator/aw8697{.c,.h,_reg.h}. */
#ifndef AW8697_CORE_H
#define AW8697_CORE_H
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
#else
#include <errno.h>
#include <stdbool.h>
#endif

struct aw8697_io {
	void *data;
	int (*read)(void *, unsigned int, unsigned int *);
	int (*write)(void *, unsigned int, unsigned int);
	void (*reset)(void *, bool);
	void (*delay_ms)(void *, unsigned int);
};

struct aw8697_profile {
	unsigned int frequency_hz;
	unsigned int drive;
	unsigned int overdrive;
};

static int aw8697_update(const struct aw8697_io *io, unsigned int reg,
			 unsigned int mask, unsigned int value)
{
	unsigned int old;
	int error = io->read(io->data, reg, &old);

	if (error)
		return error;
	return io->write(io->data, reg, (old & ~mask) | value);
}

static int aw8697_stop(const struct aw8697_io *io)
{
	unsigned int state, attempt;
	int error;

	error = aw8697_update(io, 0x05, 1, 0); /* GO */
	if (error)
		goto reset;
	for (attempt = 0; attempt < 60; attempt++) {
		error = io->read(io->data, 0x46, &state); /* GLB_STATE */
		if (error)
			goto reset;
		if (!(state & 0x0f))
			break;
		io->delay_ms(io->data, 2);
	}
	if (attempt == 60) {
		error = -ETIMEDOUT;
		goto reset;
	}
	error = aw8697_update(io, 0x04, 1, 1); /* SYSCTRL standby */
	if (!error)
		return 0;
reset:
	/* Independent of I2C: keep the physical reset asserted on any uncertainty. */
	io->reset(io->data, true);
	return error;
}

static int aw8697_initialize(const struct aw8697_io *io)
{
	unsigned int id;
	int error;

	io->reset(io->data, true);
	io->delay_ms(io->data, 2);
	io->reset(io->data, false);
	io->delay_ms(io->data, 9);
	error = io->read(io->data, 0x00, &id);
	if (error)
		goto fail;
	if (id != 0x97) {
		error = -ENODEV;
		goto fail;
	}
	error = io->write(io->data, 0x00, 0xaa); /* Software reset */
	if (error)
		goto fail;
	io->delay_ms(io->data, 4);
	error = aw8697_stop(io);
	if (error)
		goto fail;
	error = aw8697_update(io, 0x2e, 0x60, 0x40); /* PWM 24 kHz */
	if (error)
		goto fail;
	error = aw8697_update(io, 0x47, 0x04, 0); /* No automatic boost switch */
	if (error)
		goto fail;
	error = aw8697_update(io, 0x66, 0x40, 0x40); /* VBAT compensation */
	if (!error)
		return 0;
fail:
	io->reset(io->data, true);
	return error;
}

static int aw8697_start(const struct aw8697_io *io,
			const struct aw8697_profile *profile, unsigned int magnitude)
{
	unsigned int value, f0, i;
	int error;
	/* Closed-loop continuous mode, one-period wait and automatic braking.
	 * Keep reset-default current/temperature protection and boost settings.
	 * Output uses boost bypass; there is no RAM or external trigger setup. */
	static const unsigned char settings[][2] = {
		{ 0x48, 0x89 }, /* CONT_CTRL */
		{ 0x4b, 0x00 }, { 0x4c, 0x9a }, /* TD */
		{ 0x4d, 0x12 }, /* TSET */
		{ 0x72, 0x0f }, { 0x73, 0xf1 }, /* Zero-cross threshold */
		{ 0x74, 0x10 }, { 0x75, 0x08 },
		{ 0x76, 0x03 }, { 0x77, 0xf8 }, /* Back-EMF thresholds */
		{ 0x7a, 0x23 }, /* Non-zero-cross timeout */
	};

	if (!magnitude || magnitude > 65535 || profile->frequency_hz < 100 ||
	    profile->frequency_hz > 300 || !profile->drive || profile->drive > 127 ||
	    !profile->overdrive || profile->overdrive > 127) {
		error = -EINVAL;
		goto fail;
	}
	error = aw8697_stop(io);
	if (error)
		goto fail;
	error = aw8697_update(io, 0x04, 0x0f, 0x08); /* Continuous, active, bypass */
	if (error)
		goto fail;
	error = io->read(io->data, 0x02, &value); /* Clear latched interrupts */
	if (error)
		goto fail;
	error = aw8697_update(io, 0x2b, 0xe0, 0xe0); /* 1 kHz LPF */
	if (error)
		goto fail;
	for (i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
		error = io->write(io->data, settings[i][0], settings[i][1]);
		if (error)
			goto fail;
	}
	f0 = 100000000U / (profile->frequency_hz * 260U);
	error = io->write(io->data, 0x49, f0 >> 8);
	if (error)
		goto fail;
	error = io->write(io->data, 0x4a, f0 & 0xff);
	if (error)
		goto fail;
	error = aw8697_update(io, 0x78, 0x0f, 3); /* Brake count */
	if (error)
		goto fail;
	error = io->write(io->data, 0x7b, (magnitude * profile->drive + 65534) / 65535);
	if (error)
		goto fail;
	error = io->write(io->data, 0x7c, (magnitude * profile->overdrive + 65534) / 65535);
	if (error)
		goto fail;
	error = aw8697_update(io, 0x05, 1, 1);
	if (!error)
		return 0;
fail:
	/* Never issue GO after a failed setup, including an uncertain GO write. */
	io->reset(io->data, true);
	return error;
}
#endif
