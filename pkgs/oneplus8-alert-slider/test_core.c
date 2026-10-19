#include <assert.h>
#include <stdio.h>
#include "core.h"

static int settle(struct slider_state *state, int down, int up)
{
	slider_consume(state, down, up, true);
	return slider_consume(state, down, up, true);
}

int main(void)
{
	struct slider_state state = slider_initial_state();

	assert(slider_consume(&state, 53, 155, true) == SLIDER_UNKNOWN);
	assert(settle(&state, 53, 155) == SLIDER_SILENT);
	assert(slider_consume(&state, 72, 100, true) == SLIDER_SILENT);
	assert(settle(&state, 92, 99) == SLIDER_VIBRATE);
	assert(slider_consume(&state, 90, 55, true) == SLIDER_VIBRATE);
	assert(settle(&state, 149, 54) == SLIDER_RING);
	assert(slider_consume(&state, 54, 155, false) == SLIDER_RING);
	assert(slider_consume(&state, 92, 99, true) == SLIDER_RING);
	assert(slider_consume(&state, 149, 54, true) == SLIDER_RING);
	assert(settle(&state, 53, 155) == SLIDER_SILENT);
	puts("OnePlus 8 slider: all three measured states, hysteresis, and invalid-sample hold passed");
	return 0;
}
