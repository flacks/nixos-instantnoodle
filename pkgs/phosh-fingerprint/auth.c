/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Run as the desktop user. PAM owns both authentication and account policy. */
#include <security/pam_appl.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int
prepare_cancellation (void)
{
  sigset_t signals;

  /* pam_fprintd consumes SIGINT with signalfd, then synchronously releases
   * the device. Block it before PAM opens the bus so early cancellation is
   * queued instead of terminating us while the sensor is still cleaning up.
   */
  sigemptyset (&signals);
  sigaddset (&signals, SIGINT);
  return sigprocmask (SIG_BLOCK, &signals, NULL);
}

static int
conversation (int count, const struct pam_message **messages,
              struct pam_response **responses, void *data)
{
  (void) data;
  if (count <= 0 || count > PAM_MAX_NUM_MSG || !messages || !responses)
    return PAM_CONV_ERR;
  *responses = NULL;
  for (int i = 0; i < count; i++) {
    if (!messages[i] || (messages[i]->msg_style != PAM_TEXT_INFO &&
                         messages[i]->msg_style != PAM_ERROR_MSG))
      return PAM_CONV_ERR;
  }
  *responses = calloc (count, sizeof **responses);
  return *responses ? PAM_SUCCESS : PAM_BUF_ERR;
}

static int
fingerprint_authenticate (const char *username)
{
  pam_handle_t *handle = NULL;
  struct pam_conv conv = { .conv = conversation };
  const void *actual_user = NULL;
  int result, ended;
  const char *stage = "authenticate";

  result = pam_start ("phosh-fingerprint", username, &conv, &handle);
  if (result != PAM_SUCCESS)
    return 1;
  result = pam_authenticate (handle, PAM_DISALLOW_NULL_AUTHTOK);
  if (result == PAM_SUCCESS) {
    stage = "account";
    result = pam_acct_mgmt (handle, 0);
  }
  if (result == PAM_SUCCESS) {
    result = pam_get_item (handle, PAM_USER, &actual_user);
    if (result == PAM_SUCCESS && (!actual_user || strcmp (actual_user, username)))
      result = PAM_USER_UNKNOWN;
  }
  if (result != PAM_SUCCESS)
    fprintf (stderr, "Fingerprint PAM %s failed: %d\n", stage, result);
  ended = pam_end (handle, result);
  return result == PAM_SUCCESS && ended == PAM_SUCCESS ? 0 : 1;
}

#ifndef FINGERPRINT_AUTH_TEST
int
main (int argc, char **argv)
{
  struct passwd *user;
  char *username;
  int result;

  (void) argv;
  if (argc != 1 || getuid () == 0 || getuid () != geteuid ())
    return 1;
  if (prepare_cancellation ())
    return 1;
  user = getpwuid (getuid ());
  if (!user || !user->pw_name || !*user->pw_name)
    return 1;
  username = strdup (user->pw_name);
  if (!username)
    return 1;
  /* Use the real system bus, independent of the calling application's env. */
  unsetenv ("DBUS_SYSTEM_BUS_ADDRESS");
  /* The UI cancels with SIGINT and waits for PAM's synchronous Release.
   * Keep a process deadline as a last resort for an unresponsive service.
   */
  alarm (10);
  result = fingerprint_authenticate (username);
  free (username);
  return result;
}
#endif
