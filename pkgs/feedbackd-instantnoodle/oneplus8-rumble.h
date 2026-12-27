/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <string.h>

#define ONEPLUS8_DEFAULT_LEVEL 39321U  /* 60% of 65535 */

static inline int
oneplus8_alert (unsigned int level, unsigned int duration, const char *event)
{
  if (!event || level <= ONEPLUS8_DEFAULT_LEVEL || duration < 150 || duration > 250)
    return 0;

  return !strcmp (event, "phone-incoming-call") ||
         !strcmp (event, "notification-new-generic") ||
         !strcmp (event, "message-new-instant") ||
         !strcmp (event, "message-new-sms") ||
         !strcmp (event, "message-new-email");
}

/* Full range covers the named pulses emitted by the phone theme.
 * Leave anonymous app patterns and long or indefinite effects alone. */
static inline int
oneplus8_pulse (unsigned int level, unsigned int duration, const char *event)
{
  return event && *event && level > ONEPLUS8_DEFAULT_LEVEL &&
         duration > 0 && duration <= 250;
}

/* Linear ramp from the existing default after ff-memless gain to full scale.
 * The caller has already applied the theme and user limits. */
static inline unsigned int
oneplus8_alert_level (unsigned int level)
{
  const unsigned int start = ONEPLUS8_DEFAULT_LEVEL * 0xc000U / 0xffffU;

  return start + (level - ONEPLUS8_DEFAULT_LEVEL) * (0xffffU - start) /
                 (0xffffU - ONEPLUS8_DEFAULT_LEVEL);
}
