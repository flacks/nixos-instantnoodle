/* SPDX-License-Identifier: LGPL-2.1-or-later */
#pragma once
#include "touch-state.h"
#include <fcntl.h>
#include <glib-unix.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef G5_TOUCH_CONFIG
#define G5_TOUCH_CONFIG "/etc/oneplus8-fingerprint/touch.ini"
#endif

typedef struct
{
  struct g5_touch_state state;
  int fd;
  guint source, settle;
  int pending_slot, pending_id;
  gboolean armed, failed;
  void (*ready) (gpointer);
  void (*error) (gpointer, GError *);
  gpointer data;
} GoodixTouch;

static void
goodix_touch_disarm (GoodixTouch *touch)
{
  touch->armed = FALSE;
  g_clear_handle_id (&touch->settle, g_source_remove);
}

static void
goodix_touch_close (GoodixTouch *touch)
{
  goodix_touch_disarm (touch);
  g_clear_handle_id (&touch->source, g_source_remove);
  if (touch->fd >= 0)
    close (touch->fd);
  touch->fd = -1;
}

static gboolean
touch_settled (gpointer data)
{
  GoodixTouch *touch = data;

  touch->settle = 0;
  if (touch->armed && g5_touch_take (&touch->state))
    {
      touch->armed = FALSE;
      touch->ready (touch->data);
    }
  return G_SOURCE_REMOVE;
}

static void
touch_update (GoodixTouch *touch)
{
  int slot = g5_touch_candidate (&touch->state);

  if (!touch->armed)
    return;
  if (slot < 0)
    {
      g_clear_handle_id (&touch->settle, g_source_remove);
      return;
    }
  if (touch->settle && slot == touch->pending_slot &&
      touch->state.contacts[slot].id == touch->pending_id)
    return;
  g_clear_handle_id (&touch->settle, g_source_remove);
  touch->pending_slot = slot;
  touch->pending_id = touch->state.contacts[slot].id;
  /* Reject accidental taps and let the placement indication settle. */
  touch->settle = g_timeout_add (150, touch_settled, touch);
}

static gboolean
touch_snapshot (GoodixTouch *touch, gboolean require_lift)
{
  struct input_absinfo slot;
  int ids[G5_TOUCH_SLOTS + 1] = { ABS_MT_TRACKING_ID };
  int xs[G5_TOUCH_SLOTS + 1] = { ABS_MT_POSITION_X };
  int ys[G5_TOUCH_SLOTS + 1] = { ABS_MT_POSITION_Y };
  size_t bytes = (touch->state.slots + 1) * sizeof (int);
  gboolean active = FALSE;

  if (ioctl (touch->fd, EVIOCGABS (ABS_MT_SLOT), &slot) ||
      ioctl (touch->fd, EVIOCGMTSLOTS (bytes), ids) ||
      ioctl (touch->fd, EVIOCGMTSLOTS (bytes), xs) ||
      ioctl (touch->fd, EVIOCGMTSLOTS (bytes), ys) ||
      slot.value < 0 || slot.value >= touch->state.slots)
    return FALSE;
  for (int i = 0; i < touch->state.slots; i++)
    {
      if (ids[i + 1] < -1 || xs[i + 1] < 0 || xs[i + 1] >= touch->state.width ||
          ys[i + 1] < 0 || ys[i + 1] >= touch->state.height)
        return FALSE;
      touch->state.contacts[i] = (struct g5_contact) {
        .id = ids[i + 1],
        .x = xs[i + 1],
        .y = ys[i + 1],
        .have_x = true,
        .have_y = true,
      };
      active |= ids[i + 1] >= 0;
    }
  touch->state.slot = slot.value;
  touch->state.dirty = touch->state.dropped = false;
  touch->state.require_lift = require_lift && active;
  return TRUE;
}

static gboolean
touch_readable (int fd, GIOCondition condition, gpointer data)
{
  GoodixTouch *touch = data;
  struct input_event events[32];

  if (condition & (G_IO_ERR | G_IO_HUP | G_IO_NVAL))
    goto failed;
  for (unsigned batch = 0; batch < 8; batch++)
    {
      ssize_t size = read (fd, events, sizeof (events));

      if (size < 0 && (errno == EAGAIN || errno == EINTR))
        break;
      if (size <= 0 || size % sizeof (events[0]))
        goto failed;
      for (size_t i = 0; i < (size_t) size / sizeof (events[0]); i++)
        {
          int result = g5_touch_feed (&touch->state, &events[i]);

          if (result == -EOVERFLOW)
            {
              g_clear_handle_id (&touch->settle, g_source_remove);
              if (!touch_snapshot (touch, TRUE))
                goto failed;
            }
          else if (result < 0)
            goto failed;
        }
    }
  touch_update (touch);
  return G_SOURCE_CONTINUE;
failed:
  touch->source = 0;
  touch->failed = TRUE;
  goodix_touch_disarm (touch);
  touch->error (touch->data, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED,
                                                  "Fingerprint touch input stopped"));
  return G_SOURCE_REMOVE;
}

static void
goodix_touch_arm (GoodixTouch *touch)
{
  if (touch->failed)
    {
      touch->error (touch->data, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED,
                                                      "Fingerprint touch input is unavailable"));
      return;
    }
  touch->armed = TRUE;
  touch_update (touch);
}

static gboolean
goodix_touch_open (GoodixTouch *touch, void (*ready) (gpointer), void (*error_cb) (gpointer, GError *), gpointer data, GError **error)
{
  g_autoptr (GKeyFile) config = g_key_file_new ();
  g_autofree char *path = NULL, *name = NULL;
  struct stat info;
  struct input_absinfo slot, x, y;
  const char *keys[] = { "Width", "Height", "X", "Y", "Radius" };
  int values[G_N_ELEMENTS (keys)];
  char actual_name[129] = {};

  touch->fd = -1;
  touch->failed = FALSE;
  if (stat (G5_TOUCH_CONFIG, &info) || !S_ISREG (info.st_mode) || info.st_uid ||
      (info.st_mode & 022))
    goto invalid;
  if (!g_key_file_load_from_file (config, G5_TOUCH_CONFIG, G_KEY_FILE_NONE, error))
    return FALSE;
  path = g_key_file_get_string (config, "Sensor", "Input", error);
  if (!path)
    return FALSE;
  name = g_key_file_get_string (config, "Sensor", "Name", error);
  if (!name)
    return FALSE;
  for (guint i = 0; i < G_N_ELEMENTS (keys); i++)
    {
      values[i] = g_key_file_get_integer (config, "Sensor", keys[i], error);
      if (error && *error)
        return FALSE;
    }
  if (!g_str_has_prefix (path, "/dev/input/"))
    goto invalid;
  touch->fd = open (path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (touch->fd < 0 || fstat (touch->fd, &info) || !S_ISCHR (info.st_mode) ||
      ioctl (touch->fd, EVIOCGNAME (sizeof (actual_name) - 1), actual_name) < 0 ||
      g_strcmp0 (name, actual_name) ||
      ioctl (touch->fd, EVIOCGABS (ABS_MT_SLOT), &slot) ||
      ioctl (touch->fd, EVIOCGABS (ABS_MT_POSITION_X), &x) ||
      ioctl (touch->fd, EVIOCGABS (ABS_MT_POSITION_Y), &y) ||
      slot.minimum || slot.maximum < 0 || slot.maximum >= G5_TOUCH_SLOTS ||
      !g5_touch_init (&touch->state, slot.maximum + 1, values[0], values[1],
                      values[2], values[3], values[4]) ||
      x.minimum || y.minimum || x.maximum != values[0] - 1 || y.maximum != values[1] - 1 ||
      !touch_snapshot (touch, FALSE))
    goto invalid;
  touch->ready = ready;
  touch->error = error_cb;
  touch->data = data;
  touch->source = g_unix_fd_add (touch->fd, G_IO_IN | G_IO_ERR | G_IO_HUP,
                                 touch_readable, touch);
  return TRUE;
invalid:
  goodix_touch_close (touch);
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       "Fingerprint touch input does not match its configured geometry");
  return FALSE;
}
