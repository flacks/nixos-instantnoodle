/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "protocol.h"

int
main (void)
{
  guint finger = 0;

  g_assert_true (parse_match ("fingerprint_matched=1 finger_id=123 token_fields_valid=1 "
                              "token_hmac_present=1 token_hmac_verified=1",
                              &finger));
  g_assert_cmpuint (finger, ==, 123);
  g_assert_false (parse_match ("fingerprint_matched=1 finger_id=123 token_fields_valid=1 "
                               "token_hmac_present=1 token_hmac_verified=0",
                               &finger));
  g_assert_false (parse_match ("fingerprint_matched=1 finger_id=123", &finger));
  g_assert_false (parse_match ("fingerprint_matched=1 finger_id=123 token_fields_valid=0 "
                               "token_hmac_present=1 token_hmac_verified=1",
                               &finger));
  g_assert_false (parse_match ("fingerprint_matched=1 finger_id=0 token_fields_valid=1 "
                               "token_hmac_present=1 token_hmac_verified=1",
                               &finger));
  g_assert_false (parse_match ("fingerprint_matched=1 finger_id=123 token_fields_valid=1 "
                               "token_hmac_present=1 token_hmac_verified=1 trailing",
                               &finger));
  g_assert_true (parse_enrollment (
      "enrollment_sample_accepted=1 finger_id=123 remaining=0 part_status_1=0 part_status_2=0",
      &finger));
  g_assert_false (parse_enrollment (
      "enrollment_sample_accepted=1 finger_id=123 remaining=1 part_status_1=0 part_status_2=0",
      &finger));
  g_assert_false (
      parse_enrollment ("enrollment_sample_accepted=1 finger_id=123 remaining=0", &finger));
  g_assert_true (parse_candidate ("enrollment_candidate=1 finger_id=123", &finger));
  g_assert_cmpuint (finger, ==, 123);
  g_assert_false (parse_candidate ("enrollment_candidate=1 finger_id=0", &finger));
  g_assert_false (parse_candidate ("enrollment_candidate=1 finger_id=4294967295", &finger));
  g_assert_false (parse_candidate ("enrollment_candidate=1 finger_id=123 trailing", &finger));
  g_assert_false (parse_candidate ("enrollment_candidate=1", &finger));
  g_assert_true (parse_saved ("enrollment_samples=17 template_saved=1 finish=0 result=0"));
  g_assert_false (parse_saved ("enrollment_samples=17 template_saved=1 finish=1 result=0"));
  g_assert_false (parse_saved ("enrollment_samples=0 template_saved=1 finish=0 result=0"));
  g_assert_false (parse_saved ("enrollment_samples=17 template_saved=1 finish=0 result=0 extra"));
  g_assert_true (parse_deleted ("fingerprint_deleted=1 finger_id=123 already_absent=0", &finger));
  g_assert_cmpuint (finger, ==, 123);
  g_assert_true (parse_deleted ("fingerprint_deleted=1 finger_id=123 already_absent=1", &finger));
  g_assert_false (parse_deleted ("fingerprint_deleted=1 finger_id=0 already_absent=0", &finger));
  g_assert_false (parse_deleted ("fingerprint_deleted=1 finger_id=123 already_absent=2", &finger));
  g_assert_false (parse_deleted ("fingerprint_deleted=1 finger_id=123", &finger));
  g_assert_false (parse_deleted ("fingerprint_deleted=1 finger_id=123 already_absent=0 extra", &finger));
  return 0;
}
