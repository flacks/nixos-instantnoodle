// SPDX-License-Identifier: GPL-2.0-only
#ifndef ONEPLUS8_ALERT_SLIDER_CORE_H
#define ONEPLUS8_ALERT_SLIDER_CORE_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdbool.h>
#endif

enum slider_profile {
	SLIDER_UNKNOWN = -1,
	SLIDER_SILENT = 0,
	SLIDER_VIBRATE = 1,
	SLIDER_RING = 2,
};

struct slider_state {
	int profile;
	int candidate;
	unsigned int count;
};

static inline struct slider_state slider_initial_state(void)
{
	return (struct slider_state) { .profile = SLIDER_UNKNOWN,
		.candidate = SLIDER_UNKNOWN, .count = 0 };
}

/* The measured difference is about +100, +7, -95 at the three detents.
 * Releasing a detent has a wider dead band than entering it. Both sensors
 * must return fresh data twice before publishing a new position.
 */
static inline int slider_classify(int difference, int profile)
{
	if (profile == SLIDER_SILENT && difference >= 25)
		return SLIDER_SILENT;
	if (profile == SLIDER_RING && difference <= -25)
		return SLIDER_RING;
	if (difference >= 45)
		return SLIDER_SILENT;
	if (difference <= -45)
		return SLIDER_RING;
	return SLIDER_VIBRATE;
}

static inline int slider_consume(struct slider_state *state, int down, int up,
				 bool valid)
{
	int next;

	if (!valid) {
		state->candidate = SLIDER_UNKNOWN;
		state->count = 0;
		return state->profile;
	}
	next = slider_classify(up - down, state->profile);
	if (next == state->profile) {
		state->candidate = SLIDER_UNKNOWN;
		state->count = 0;
		return state->profile;
	}
	if (next != state->candidate) {
		state->candidate = next;
		state->count = 1;
		return state->profile;
	}
	if (++state->count >= 2) {
		state->profile = next;
		state->candidate = SLIDER_UNKNOWN;
		state->count = 0;
	}
	return state->profile;
}

#endif
