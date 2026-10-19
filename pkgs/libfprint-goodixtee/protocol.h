/* SPDX-License-Identifier: LGPL-2.1-or-later */
#pragma once
#include <glib.h>
#include <stdio.h>

/* The helper is a fixed executable. Treat incomplete numeric records as errors
 * rather than inferring a successful operation from a substring in its log.
 */
static gboolean
parse_match (const gchar *line, guint *finger)
{
  int end = 0;

  if (sscanf (line,
              "fingerprint_matched=1 finger_id=%u token_fields_valid=1 token_hmac_present=1 "
              "token_hmac_verified=1%n",
              finger, &end) != 1 ||
      !end || line[end])
    return FALSE;
  return *finger != 0 && *finger != G_MAXUINT;
}

static gboolean
parse_enrollment (const gchar *line, guint *finger)
{
  guint first, second;
  int end = 0;

  if (sscanf (line,
              "enrollment_sample_accepted=1 finger_id=%u remaining=0 part_status_1=%u "
              "part_status_2=%u%n",
              finger, &first, &second, &end) != 3 ||
      !end || line[end])
    return FALSE;
  return *finger != 0 && *finger != G_MAXUINT;
}

static gboolean
parse_candidate (const gchar *line, guint *finger)
{
  int end = 0;

  return sscanf (line, "enrollment_candidate=1 finger_id=%u%n", finger, &end) == 1 &&
         end && !line[end] && *finger && *finger != G_MAXUINT;
}

static gboolean
parse_saved (const gchar *line)
{
  guint samples;
  int end = 0;

  return sscanf (line, "enrollment_samples=%u template_saved=1 finish=0 result=0%n", &samples, &end) == 1 &&
         end && !line[end] && samples > 0 && samples <= 96;
}

static gboolean
parse_deleted (const gchar *line, guint *finger)
{
  guint absent;
  int end = 0;

  return sscanf (line, "fingerprint_deleted=1 finger_id=%u already_absent=%u%n",
                 finger, &absent, &end) == 2 &&
         end && !line[end] && *finger && *finger != G_MAXUINT && absent <= 1;
}
