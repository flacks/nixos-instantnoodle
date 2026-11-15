/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright 2026 Jean Lucas <jean@4ray.co> */
#ifndef ONEPLUS8_CURRENT_SENSE_TRANSACTION_H
#define ONEPLUS8_CURRENT_SENSE_TRANSACTION_H
#ifdef __KERNEL__
#include <linux/errno.h>
#else
#include <errno.h>
#endif

#define SENSE_ADC 0x1282u
#define SENSE_BIT 0x40u
#define SENSE_USB 0x1310u
#define SENSE_MAIN 0x1042u
#define SENSE_STATE 0x1006u

struct sense_ops {
	int (*read)(void *, unsigned int, unsigned int *);
	int (*update)(void *, unsigned int, unsigned int, unsigned int);
	int (*wait)(void *, unsigned int);
	void (*phase)(void *, const char *, unsigned int);
};

struct sense_result {
	unsigned int original, readback, owned, restored;
	unsigned int forward_writes, inverse_writes;
};

static inline int sense_guard(const struct sense_ops *o, void *c)
{
	unsigned int usb, main, state;
	int rc;

	rc = o->read(c, SENSE_USB, &usb);
	if (rc)
		return rc;
	rc = o->read(c, SENSE_MAIN, &main);
	if (rc)
		return rc;
	rc = o->read(c, SENSE_STATE, &state);
	if (rc)
		return rc;
	return (usb & 0x10) || (main & 1) || (state & 7) != 7 ? -EBUSY : 0;
}

static inline int sense_observe(const struct sense_ops *o, void *c,
				unsigned int seconds)
{
	int rc;

	for (unsigned int n = 0; n < seconds; ++n) {
		rc = sense_guard(o, c);
		if (rc)
			return rc;
		rc = o->wait(c, 1000);
		if (rc)
			return rc;
	}
	rc = sense_guard(o, c);
	return rc ? rc : o->wait(c, 0);
}

static inline int sense_restore(const struct sense_ops *o, void *c,
				struct sense_result *r)
{
	unsigned int value;
	int rc, read_rc;

	for (unsigned int n = 0; n < 2; ++n) {
		++r->inverse_writes;
		rc = o->update(c, SENSE_ADC, SENSE_BIT, r->original & SENSE_BIT);
		/* A transport error may follow a physically accepted write. */
		read_rc = o->read(c, SENSE_ADC, &value);
		if (!read_rc && (value & SENSE_BIT) == (r->original & SENSE_BIT)) {
			r->readback = value;
			r->owned = 0;
			r->restored = 1;
			return 0;
		}
		if (!rc)
			rc = read_rc ? read_rc : -EUCLEAN;
	}
	return rc;
}

static inline int sense_run(const struct sense_ops *o, void *c,
			   struct sense_result *r)
{
	unsigned int value;
	int rc, cleanup;

	*r = (struct sense_result) { 0 };
	rc = sense_guard(o, c);
	if (rc)
		return rc;
	rc = o->read(c, SENSE_ADC, &r->original);
	if (rc)
		return rc;
	if (r->original & SENSE_BIT)
		return -EALREADY;
	if (r->original != 0xbf)
		return -EUCLEAN;
	o->phase(c, "baseline", r->original);
	rc = sense_observe(o, c, 5);
	if (rc)
		return rc;
	rc = o->read(c, SENSE_ADC, &value);
	if (rc || value != r->original)
		return rc ? rc : -EUCLEAN;
	rc = o->wait(c, 0);
	if (rc)
		return rc;
	/* Publish ownership before a possibly partial forward write. */
	r->owned = 1;
	++r->forward_writes;
	rc = o->update(c, SENSE_ADC, SENSE_BIT, SENSE_BIT);
	if (rc)
		goto restore;
	rc = o->read(c, SENSE_ADC, &value);
	if (rc)
		goto restore;
	if (value != (r->original | SENSE_BIT)) {
		rc = -EUCLEAN;
		goto restore;
	}
	o->phase(c, "enabled", value);
	rc = sense_observe(o, c, 15);
restore:
	cleanup = sense_restore(o, c, r);
	if (cleanup)
		return cleanup;
	o->phase(c, "restored", r->readback);
	if (!rc)
		rc = sense_observe(o, c, 5);
	return rc;
}
#endif
