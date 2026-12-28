// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include "core.h"

static int sample(struct slider_state *state, int down, int up, long long ms)
{
	assert(slider_consume(state, down, up, ms, ms + 1));
	return state->profile;
}

static void test_detents(void)
{
	struct slider_state state = slider_initial_state();

	assert(sample(&state, 53, 155, 0) == SLIDER_UNKNOWN);
	assert(sample(&state, 53, 155, 110) == SLIDER_SILENT);
	assert(sample(&state, 72, 100, 310) == SLIDER_SILENT);
	assert(sample(&state, 92, 99, 510) == SLIDER_SILENT);
	assert(sample(&state, 92, 99, 710) == SLIDER_VIBRATE);
	assert(sample(&state, 90, 55, 910) == SLIDER_VIBRATE);
	assert(sample(&state, 149, 54, 1110) == SLIDER_VIBRATE);
	assert(sample(&state, 149, 54, 1310) == SLIDER_RING);
	assert(sample(&state, 92, 99, 1510) == SLIDER_RING);
	assert(sample(&state, 149, 54, 1710) == SLIDER_RING);
	assert(sample(&state, 92, 99, 1910) == SLIDER_RING);
	assert(sample(&state, 92, 99, 2110) == SLIDER_VIBRATE);
}

static void test_freshness(void)
{
	struct slider_state state = slider_initial_state();

	/* A missed sensor during probe breaks the initial confirmation. */
	assert(sample(&state, 149, 54, 0) == SLIDER_UNKNOWN);
	slider_invalidate(&state);
	assert(sample(&state, 149, 54, 220) == SLIDER_UNKNOWN);
	assert(slider_consume(&state, 149, 54, 619, 718));
	assert(state.profile == SLIDER_RING);

	/* A stale Silent/Vibrate pair would otherwise confirm Silent. */
	assert(sample(&state, 53, 155, 820) == SLIDER_RING);
	assert(!slider_consume(&state, 53, 99, 1020, 1120));
	assert(state.profile == SLIDER_RING && state.candidate == SLIDER_UNKNOWN);
	assert(sample(&state, 53, 155, 1320) == SLIDER_RING);
	assert(sample(&state, 53, 155, 1720) == SLIDER_RING);
	assert(sample(&state, 53, 155, 1920) == SLIDER_SILENT);

	assert(sample(&state, 92, 99, 2120) == SLIDER_SILENT);
	assert(!slider_consume(&state, 92, 99, 2320, 2319));
	assert(sample(&state, 92, 99, 2520) == SLIDER_SILENT);
	assert(sample(&state, 92, 99, 2520) == SLIDER_SILENT);
	assert(sample(&state, 92, 99, 2400) == SLIDER_SILENT);
	slider_invalidate(&state);
	assert(sample(&state, 92, 99, 2600) == SLIDER_SILENT);
	assert(sample(&state, 92, 99, 2800) == SLIDER_VIBRATE);
}

int main(void)
{
	test_detents();
	test_freshness();
	puts("OnePlus 8 slider: measured states, hysteresis, interrupted and delayed pairs passed");
	return 0;
}
