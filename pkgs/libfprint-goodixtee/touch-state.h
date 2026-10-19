/* SPDX-License-Identifier: LGPL-2.1-or-later */
#pragma once
#include <errno.h>
#include <linux/input.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define G5_TOUCH_SLOTS 32

struct g5_contact
{
  int id, x, y;
  bool have_x, have_y;
};

struct g5_touch_state
{
  struct g5_contact contacts[G5_TOUCH_SLOTS];
  int slots, slot, width, height, x, y, radius;
  int consumed_slot, consumed_id;
  bool dirty, dropped, require_lift;
};

static bool
g5_touch_init (struct g5_touch_state *state, int slots, int width, int height, int x, int y, int radius)
{
  if (slots < 1 || slots > G5_TOUCH_SLOTS || width < 1 || height < 1 ||
      width > 32768 || height > 32768 || radius < 1 || x < radius || y < radius ||
      radius > width - x || radius > height - y)
    return false;
  memset (state, 0, sizeof (*state));
  state->slots = slots;
  state->width = width;
  state->height = height;
  state->x = x;
  state->y = y;
  state->radius = radius;
  state->consumed_slot = state->consumed_id = -1;
  for (int i = 0; i < slots; i++)
    state->contacts[i].id = -1;
  return true;
}

static int
g5_touch_feed (struct g5_touch_state *state, const struct input_event *event)
{
  struct g5_contact *contact = &state->contacts[state->slot];

  if (event->type == EV_SYN && event->code == SYN_DROPPED)
    {
      state->dropped = state->dirty = true;
      return 0;
    }
  if (state->dropped)
    return event->type == EV_SYN && event->code == SYN_REPORT ? -EOVERFLOW : 0;
  if (event->type == EV_SYN && event->code == SYN_REPORT)
    {
      bool active = false;

      for (int i = 0; i < state->slots; i++)
        active |= state->contacts[i].id >= 0;
      if (!active)
        {
          state->require_lift = false;
          state->consumed_slot = state->consumed_id = -1;
        }
      state->dirty = false;
      return 1;
    }
  if (event->type != EV_ABS)
    return 0;
  switch (event->code)
    {
    case ABS_MT_SLOT:
      if (event->value < 0 || event->value >= state->slots)
        return -EPROTO;
      state->slot = event->value;
      break;
    case ABS_MT_TRACKING_ID:
      if (event->value < -1)
        return -EPROTO;
      contact->id = event->value;
      break;
    case ABS_MT_POSITION_X:
      if (event->value < 0 || event->value >= state->width)
        return -EPROTO;
      contact->x = event->value;
      contact->have_x = true;
      break;
    case ABS_MT_POSITION_Y:
      if (event->value < 0 || event->value >= state->height)
        return -EPROTO;
      contact->y = event->value;
      contact->have_y = true;
      break;
    default:
      return 0;
    }
  state->dirty = true;
  return 0;
}

static int
g5_touch_candidate (const struct g5_touch_state *state)
{
  int slot = -1;

  if (state->dirty || state->dropped || state->require_lift)
    return -1;
  for (int i = 0; i < state->slots; i++)
    if (state->contacts[i].id >= 0)
      {
        if (slot >= 0)
          return -1;
        slot = i;
      }
  if (slot >= 0)
    {
      const struct g5_contact *contact = &state->contacts[slot];
      int64_t dx = (int64_t) contact->x - state->x;
      int64_t dy = (int64_t) contact->y - state->y;

      if (!contact->have_x || !contact->have_y ||
          dx * dx + dy * dy > (int64_t) state->radius * state->radius ||
          (slot == state->consumed_slot && contact->id == state->consumed_id))
        return -1;
    }
  return slot;
}

static bool
g5_touch_take (struct g5_touch_state *state)
{
  int slot = g5_touch_candidate (state);

  if (slot < 0)
    return false;
  state->consumed_slot = slot;
  state->consumed_id = state->contacts[slot].id;
  return true;
}
