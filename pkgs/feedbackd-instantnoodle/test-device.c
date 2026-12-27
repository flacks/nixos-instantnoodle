/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test the real service backend, with no device file or running daemon. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <gio/gio.h>
#include "fbd-dev-vibra.h"

static const char *tag, *path, *motor;
static int gain, no_gain, fail_gain, absent, playing;
static int fail_play, fail_erase, interrupt_gain, interrupt_erase;
static struct ff_effect last;

static int mock_open (void)
{
  if (absent) {
    errno = ENODEV;
    return -1;
  }
  return 88;
}

static int mock_ioctl (unsigned long request, unsigned long arg)
{
  if (request == EVIOCGNAME (80)) {
    if (!motor)
      return -1;
    return 1 + g_strlcpy ((char *) arg, motor, 80);
  }
  if (request == EVIOCSFF) {
    struct ff_effect *effect = (struct ff_effect *) arg;
    assert (effect->id == -1);
    effect->id = 3;
    last = *effect;
  } else if (request == EVIOCRMFF) {
    assert (arg == 3);
    if (interrupt_erase) {
      interrupt_erase = 0;
      errno = EINTR;
      return -1;
    }
    if (fail_erase) {
      errno = fail_erase;
      return -1;
    }
    playing = 0;
  } else {
    unsigned long *bits = (unsigned long *) arg;
    const int word = 8 * sizeof (*bits);
    assert (request == EVIOCGBIT (EV_FF, _IOC_SIZE (request)));
    memset (bits, 0, _IOC_SIZE (request));
    bits[FF_RUMBLE / word] |= 1UL << (FF_RUMBLE % word);
    bits[FF_PERIODIC / word] |= 1UL << (FF_PERIODIC % word);
    if (!no_gain)
      bits[FF_GAIN / word] |= 1UL << (FF_GAIN % word);
  }
  return 0;
}

static ssize_t mock_write (const struct input_event *ev)
{
  assert (ev->type == EV_FF);
  if (ev->code == FF_GAIN) {
    if (interrupt_gain) {
      interrupt_gain = 0;
      errno = EINTR;
      return -1;
    }
    if (fail_gain) {
      errno = EIO;
      return -1;
    }
    gain = ev->value;
  } else {
    assert (ev->code == 3);
    if (fail_play) {
      errno = EIO;
      return -1;
    }
    playing = ev->value;
  }
  return sizeof (*ev);
}

#define open(...) mock_open ()
#define close(fd) ((void) (playing = 0))
#define ioctl(fd, request, arg) mock_ioctl (request, (unsigned long) (arg))
#define write(fd, p, n) mock_write (p)
#define g_udev_device_get_device_file(d) "/unavailable"
#define g_udev_device_get_property(d, key) (strcmp (key, "ONEPLUS8_ALERT_GAIN") == 0 ? tag : path)
#undef G_LOG_DOMAIN
#include "fbd-dev-vibra.c"

static FbdDevVibra *make_device (gboolean expected)
{
  GError *err = NULL;
  FbdDevVibra *dev = g_initable_new (FBD_TYPE_DEV_VIBRA, NULL, &err, NULL);
  assert (expected == !!dev && expected == !err);
  g_clear_error (&err);
  return dev;
}

static void check (FbdDevVibra *dev, const char *event, double scale, int expected_gain)
{
  assert (fbd_dev_vibra_rumble (dev, scale, 150, TRUE, event));
  assert (playing == 1 && last.type == FF_RUMBLE && last.replay.length == 150);
  assert (gain == expected_gain && !last.u.rumble.weak_magnitude);
  assert (last.u.rumble.strong_magnitude == (unsigned int) (scale * 65535));
  assert (fbd_dev_vibra_stop (dev) && !playing && !fbd_dev_vibra_is_busy (dev));
}

int main (void)
{
  const char *alert = "message-new-instant";
  FbdDevVibra *dev;

  absent = 1;
  make_device (FALSE);
  absent = 0;
  dev = make_device (TRUE);
  assert (gain == 0xc000);
  check (dev, alert, 1.0, 0xc000);
  g_object_unref (dev);

  path = "platform-a8c000.i2c";
  for (int i = 0; i < 3; i++) {
    motor = i == 0 ? NULL : i == 1 ? "Other motor" : "Awinic AW8697 haptics";
    dev = make_device (TRUE);
    const int high = i == 2 && ONEPLUS8_FULL_RANGE ? 0xffff : 0xc000;
    check (dev, alert, 1.0, high);
    check (dev, NULL, 1.0, 0xc000);
    for (int pulse = 0; pulse < 64; pulse++) {
      assert (fbd_dev_vibra_rumble (dev, 1.0, 35, TRUE, "key-pressed"));
      assert (playing && gain == high);
      assert (fbd_dev_vibra_stop (dev) && gain == 0xc000 && !playing);
    }
    assert (fbd_dev_vibra_rumble (dev, 1.0, 1000, TRUE, alert));
    assert (gain == 0xc000 && fbd_dev_vibra_stop (dev));
    check (dev, "button-pressed", 0.6, 0xc000);
    g_object_unref (dev);
  }
  path = "other";
  dev = make_device (TRUE);
  check (dev, "key-pressed", 1.0, 0xc000);
  g_object_unref (dev);

  tag = "1";
  gain = 0;
  no_gain = 1;
  dev = make_device (TRUE);
  check (dev, alert, 1.0, 0);
  g_object_unref (dev);
  no_gain = 0;
  fail_gain = 1;
  make_device (FALSE);
  assert (!gain && !playing);
  fail_gain = 0;
  dev = make_device (TRUE);
  check (dev, alert, 0.6, 0xc000);
  interrupt_gain = interrupt_erase = 1;
  check (dev, alert, 1.0, 0xffff);
  assert (!interrupt_gain && !interrupt_erase && gain == 0xc000);
  check (dev, NULL, 1.0, 0xc000);
  check (dev, "key-pressed", 1.0, 0xc000);
  assert (fbd_dev_vibra_rumble (dev, 0.8, 150, TRUE, alert));
  assert (gain == 0xffff && last.u.rumble.strong_magnitude == 47513);
  assert (!fbd_dev_vibra_rumble (dev, 1.0, 30, FALSE, NULL));
  assert (!fbd_dev_vibra_rumble (dev, 1.0, 35, TRUE, "key-pressed"));
  assert (!fbd_dev_vibra_periodic (dev, 100, 1.0, 0, 0));
  assert (playing && gain == 0xffff);

  assert (fbd_dev_vibra_remove_effect (dev) && !playing && gain == 0xc000);
  assert (!fbd_dev_vibra_rumble (dev, 1.0, 30, FALSE, NULL));
  assert (fbd_dev_vibra_rumble (dev, 1.0, 30, TRUE, NULL));
  assert (fbd_dev_vibra_rumble (dev, 1.0, 30, FALSE, NULL));
  assert (fbd_dev_vibra_stop (dev) && !playing && gain == 0xc000);
  fail_gain = 1;
  check (dev, alert, 1.0, 0xc000);
  fail_gain = 0;
  fail_play = 1;
  g_test_expect_message ("fbd-dev-vibra", G_LOG_LEVEL_WARNING, "*play rumbling*");
  assert (!fbd_dev_vibra_rumble (dev, 1.0, 150, TRUE, alert));
  g_test_assert_expected_messages ();
  assert (!playing && gain == 0xc000 && !fbd_dev_vibra_is_busy (dev));
  fail_play = 0;
  assert (fbd_dev_vibra_rumble (dev, 1.0, 150, TRUE, alert));
  fail_erase = EIO;
  g_test_expect_message ("fbd-dev-vibra", G_LOG_LEVEL_WARNING, "*erase effect*");
  assert (!fbd_dev_vibra_stop (dev));
  g_test_assert_expected_messages ();
  assert (gain == 0xc000 && !fbd_dev_vibra_rumble (dev, 1.0, 30, FALSE, NULL));
  g_test_expect_message ("fbd-dev-vibra", G_LOG_LEVEL_WARNING, "*erase effect*");
  assert (fbd_dev_vibra_is_busy (dev));
  g_test_assert_expected_messages ();
  fail_erase = 0;
  assert (!fbd_dev_vibra_is_busy (dev) && !playing);
  assert (fbd_dev_vibra_rumble (dev, 1.0, 150, TRUE, alert));
  playing = 0;
  fail_erase = EINVAL;
  assert (fbd_dev_vibra_stop (dev) && gain == 0xc000 && !fbd_dev_vibra_is_busy (dev));
  fail_erase = 0;
  assert (fbd_dev_vibra_rumble (dev, 1.0, 150, TRUE, alert));
  fail_gain = 1;
  assert (!fbd_dev_vibra_stop (dev) && !playing);
  assert (!fbd_dev_vibra_rumble (dev, 1.0, 35, TRUE, "key-pressed"));
  fail_gain = 0;
  check (dev, "key-pressed", 1.0, 0xc000);
  assert (fbd_dev_vibra_rumble (dev, 1.0, 150, TRUE, alert));
  g_object_unref (dev);
  assert (gain == 0xc000 && !playing);
  return 0;
}
