/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "touch-state.h"
#include <assert.h>
#include <stdio.h>

static int
feed (struct g5_touch_state *state, unsigned type, unsigned code, int value)
{
  const struct input_event event = { .type = type, .code = code, .value = value };
  return g5_touch_feed (state, &event);
}

static void
down (struct g5_touch_state *state, int slot, int id, int x, int y)
{
  assert (!feed (state, EV_ABS, ABS_MT_SLOT, slot));
  assert (!feed (state, EV_ABS, ABS_MT_TRACKING_ID, id));
  assert (!feed (state, EV_ABS, ABS_MT_POSITION_X, x));
  assert (!feed (state, EV_ABS, ABS_MT_POSITION_Y, y));
}

static void
sync_frame (struct g5_touch_state *state)
{
  assert (feed (state, EV_SYN, SYN_REPORT, 0) == 1);
}

int
main (void)
{
  struct g5_touch_state state;

  assert (!g5_touch_init (&state, 33, 1080, 2400, 540, 1910, 127));
  assert (!g5_touch_init (&state, 16, 1080, 2400, 540, 2390, 127));
  assert (g5_touch_init (&state, 16, 1080, 2400, 540, 1910, 127));
  assert (g5_touch_candidate (&state) == -1);
  assert (!g5_touch_take (&state));
  down (&state, 3, 50, 540, 1910);
  assert (!g5_touch_take (&state)); /* Never use an incomplete input frame. */
  sync_frame (&state);
  assert (g5_touch_candidate (&state) == 3);
  assert (g5_touch_take (&state));
  assert (!g5_touch_take (&state)); /* One capture per contact. */
  assert (!feed (&state, EV_ABS, ABS_MT_POSITION_X, 545));
  sync_frame (&state);
  assert (!g5_touch_take (&state));
  assert (!feed (&state, EV_ABS, ABS_MT_TRACKING_ID, -1));
  sync_frame (&state);
  assert (!g5_touch_take (&state));
  down (&state, 3, 51, 560, 1900);
  sync_frame (&state);
  assert (g5_touch_take (&state));

  /* A second contact or a press outside the physical sensor cannot trigger. */
  down (&state, 0, 52, 540, 1910);
  sync_frame (&state);
  assert (!g5_touch_take (&state));
  assert (!feed (&state, EV_ABS, ABS_MT_TRACKING_ID, -1));
  down (&state, 3, 53, 100, 100);
  sync_frame (&state);
  assert (!g5_touch_take (&state));
  assert (!feed (&state, EV_ABS, ABS_MT_POSITION_X, 540));
  assert (!feed (&state, EV_ABS, ABS_MT_POSITION_Y, 1910));
  sync_frame (&state);
  assert (g5_touch_take (&state));

  /* Protocol B retains unchanged slot coordinates across contact identities. */
  assert (!feed (&state, EV_ABS, ABS_MT_TRACKING_ID, 54));
  sync_frame (&state);
  assert (g5_touch_take (&state));
  assert (!feed (&state, EV_ABS, ABS_MT_POSITION_X, 540));
  assert (!feed (&state, EV_ABS, ABS_MT_POSITION_Y, 1910));
  sync_frame (&state);
  assert (!g5_touch_take (&state));
  assert (feed (&state, EV_ABS, ABS_MT_SLOT, 16) == -EPROTO);

  assert (!feed (&state, EV_SYN, SYN_DROPPED, 0));
  assert (!g5_touch_take (&state));
  assert (feed (&state, EV_SYN, SYN_REPORT, 0) == -EOVERFLOW);
  puts ("Touch frames require one fresh contact over the sensor");
  return 0;
}
