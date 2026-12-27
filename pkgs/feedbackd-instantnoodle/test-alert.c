/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include "oneplus8-rumble.h"

int main (void)
{
  const char *alert = "notification-new-generic";
  unsigned int prev = 0;

  for (unsigned int i = 0; i <= 65535; i++) {
    unsigned int base = i * 49152U / 65535U;
    int eligible = oneplus8_alert (i, 150, alert);
    unsigned int level = eligible ? oneplus8_alert_level (i) : base;

    assert (eligible == (i > 39321));
    assert (level >= prev && level >= base && level <= i);
    assert (!oneplus8_alert (i, 150, "key-pressed"));
    assert (!oneplus8_alert (i, 150, "fingerprint-success"));
    assert (!oneplus8_alert (i, 150, "fingerprint-rejected"));
    assert (!oneplus8_alert (i, 150, NULL));
    assert (!oneplus8_alert (i, 149, alert));
    assert (!oneplus8_alert (i, 251, alert));
    assert (oneplus8_pulse (i, 35, "key-pressed") == eligible);
    assert (oneplus8_pulse (i, 35, "button-pressed") == eligible);
    assert (oneplus8_pulse (i, 28, "fingerprint-rejected") == eligible);
    assert (oneplus8_pulse (i, 250, "phone-incoming-call") == eligible);
    assert (!oneplus8_pulse (i, 35, NULL));
    assert (!oneplus8_pulse (i, 35, ""));
    assert (!oneplus8_pulse (i, 0, "key-pressed"));
    assert (!oneplus8_pulse (i, 251, "phone-incoming-call"));
    prev = level;
  }
  assert (prev == 65535);
  assert (oneplus8_alert (65535, 150, "message-new-email"));
  assert (oneplus8_alert (65535, 150, "message-new-instant"));
  assert (oneplus8_alert (65535, 200, "message-new-sms"));
  assert (oneplus8_alert (65535, 250, "phone-incoming-call"));
  return 0;
}
