// SPDX-License-Identifier: GPL-2.0-only
#ifndef ONEPLUS8_ALERT_SLIDER_CORE_H
#define ONEPLUS8_ALERT_SLIDER_CORE_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdbool.h>
#endif

#define SLIDER_POLL_MS 200
/* One 10 Hz conversion for a pair and two polling periods between starts. */
#define SLIDER_PAIR_LIMIT_MS 100
#define SLIDER_GAP_LIMIT_MS (2 * SLIDER_POLL_MS)

enum slider_profile {
	SLIDER_UNKNOWN = -1,
	SLIDER_SILENT = 0,
	SLIDER_VIBRATE = 1,
	SLIDER_RING = 2,
};

struct slider_state {
	int profile;
	int candidate;
	long long candidate_ms;
};

static inline struct slider_state slider_initial_state(void)
{
	return (struct slider_state) { .profile = SLIDER_UNKNOWN,
		.candidate = SLIDER_UNKNOWN };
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

static inline void slider_invalidate(struct slider_state *state)
{
	state->candidate = SLIDER_UNKNOWN;
}

/* The Hall reads are separate transfers. Discard a slow pair entirely.
 * A fresh pair after a missed poll can start, but cannot confirm, a change.
 */
static inline bool slider_consume(struct slider_state *state, int down, int up,
				  long long start_ms, long long end_ms)
{
	int next;

	if (start_ms < 0 || end_ms < start_ms ||
	    end_ms - start_ms >= SLIDER_PAIR_LIMIT_MS) {
		slider_invalidate(state);
		return false;
	}
	next = slider_classify(up - down, state->profile);
	if (next == state->profile) {
		slider_invalidate(state);
	} else if (next == state->candidate && start_ms > state->candidate_ms &&
		   start_ms - state->candidate_ms < SLIDER_GAP_LIMIT_MS) {
		state->profile = next;
		slider_invalidate(state);
	} else {
		state->candidate = next;
		state->candidate_ms = start_ms;
	}
	return true;
}

#endif
