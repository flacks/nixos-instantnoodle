/* SPDX-License-Identifier: GPL-3.0-or-later */
#define FINGERPRINT_AUTH_TEST
#include "auth.c"
#include <assert.h>
#include <sys/signalfd.h>

static int auth_result, account_result, end_result, start_result;
static int account_calls, end_calls, ended_with;
static const char *mapped_user = "test";
static const struct pam_conv *pam_conversation;

int
pam_start (const char *service, const char *user, const struct pam_conv *conv,
           pam_handle_t **handle)
{
  assert (!strcmp (service, "phosh-fingerprint"));
  assert (!strcmp (user, "test"));
  pam_conversation = conv;
  *handle = (void *) 1;
  return start_result;
}
int
pam_authenticate (pam_handle_t *handle, int flags)
{
  struct pam_message message = { .msg_style = PAM_TEXT_INFO, .msg = "Touch sensor" };
  const struct pam_message *messages[] = { &message };
  struct pam_response *response = NULL;
  (void) handle;
  assert (flags == PAM_DISALLOW_NULL_AUTHTOK);
  assert (pam_conversation->conv (1, messages, &response, NULL) == PAM_SUCCESS);
  free (response);
  return auth_result;
}
int
pam_acct_mgmt (pam_handle_t *handle, int flags)
{
  (void) handle;
  assert (!flags);
  account_calls++;
  return account_result;
}
int
pam_get_item (const pam_handle_t *handle, int item, const void **value)
{
  (void) handle;
  assert (item == PAM_USER);
  *value = mapped_user;
  return PAM_SUCCESS;
}
int
pam_end (pam_handle_t *handle, int status)
{
  (void) handle;
  end_calls++;
  ended_with = status;
  return end_result;
}
static void
test_cancellation_mask (void)
{
  sigset_t before, blocked;
  struct signalfd_siginfo event;
  int fd;

  assert (!sigprocmask (SIG_BLOCK, NULL, &before));
  assert (!prepare_cancellation ());
  assert (!sigprocmask (SIG_BLOCK, NULL, &blocked));
  assert (sigismember (&blocked, SIGINT) == 1);
  assert (!raise (SIGINT)); /* Preserve cancellation before PAM creates its fd. */
  fd = signalfd (-1, &blocked, SFD_CLOEXEC | SFD_NONBLOCK);
  assert (fd >= 0);
  assert (read (fd, &event, sizeof event) == sizeof event);
  assert (event.ssi_signo == SIGINT);
  close (fd);
  assert (!sigprocmask (SIG_SETMASK, &before, NULL));
}

int
main (void)
{
  test_cancellation_mask ();
  struct pam_message message = { .msg_style = PAM_PROMPT_ECHO_OFF };
  const struct pam_message *messages[] = { &message };
  struct pam_response *response = NULL;
  assert (conversation (1, messages, &response, NULL) == PAM_CONV_ERR);
  assert (!response);
  assert (conversation (0, messages, &response, NULL) == PAM_CONV_ERR);
  assert (!fingerprint_authenticate ("test"));
  assert (account_calls == 1 && end_calls == 1 && ended_with == PAM_SUCCESS);
  auth_result = PAM_AUTH_ERR;
  assert (fingerprint_authenticate ("test") == 1);
  assert (account_calls == 1 && end_calls == 2 && ended_with == PAM_AUTH_ERR);
  auth_result = PAM_SUCCESS;
  account_result = PAM_ACCT_EXPIRED;
  assert (fingerprint_authenticate ("test") == 1);
  assert (ended_with == PAM_ACCT_EXPIRED);
  account_result = PAM_NEW_AUTHTOK_REQD;
  assert (fingerprint_authenticate ("test") == 1);
  account_result = PAM_SUCCESS;
  mapped_user = "another";
  assert (fingerprint_authenticate ("test") == 1);
  assert (ended_with == PAM_USER_UNKNOWN);
  mapped_user = "test";
  end_result = PAM_SYSTEM_ERR;
  assert (fingerprint_authenticate ("test") == 1);
  end_result = PAM_SUCCESS;
  start_result = PAM_SYSTEM_ERR;
  int count = end_calls;
  assert (fingerprint_authenticate ("test") == 1);
  assert (end_calls == count);
  puts ("Fingerprint PAM boundary checks passed");
  return 0;
}
