// SPDX-License-Identifier: GPL-2.0-only
/* Resident Keymaster access; no credential enrollment or boot configuration. */
#include "keymaster.h"
#include "auth-token-tee.h"
#include <signal.h>
#include <sys/resource.h>

static volatile sig_atomic_t auth_cancelled;

static void cancel_auth(int signal_number)
{
	(void)signal_number;
	auth_cancelled = 1;
}

/* No user credential is read. This disposable key uses a test-only SID and a
 * syntactically valid fingerprint token with an intentionally invalid MAC.
 */
static int reject_invalid_token(void)
{
	struct km_auth_tee tee;
	struct sigaction action = {.sa_handler = cancel_auth};
	struct rlimit core = {0, 0};
	uint8_t token[KM_AUTH_TOKEN_BYTES] = {};
	int ret, finish = -EINPROGRESS, cleanup;
	bool generated = false, begun = false, rejected = false;

	auth_cancelled = 0;
	sigemptyset(&action.sa_mask);
	if (setrlimit(RLIMIT_CORE, &core) || sigaction(SIGINT, &action, NULL) ||
	    sigaction(SIGTERM, &action, NULL))
		return error("set authentication probe controls");
	ret = km_auth_tee_open(&tee);
	if (!ret && !auth_cancelled) {
		ret = km_auth_generate(&tee.auth, 1);
		generated = !ret;
	}
	if (!ret && !auth_cancelled) {
		ret = km_auth_begin(&tee.auth);
		begun = !ret;
	}
	if (!ret && !auth_cancelled) {
		km_auth_put64(token + 1, tee.auth.operation);
		km_auth_put64(token + 9, 1);
		token[28] = 2; /* Big-endian fingerprint authenticator type. */
		token[36] = 1; /* Big-endian timestamp; per-operation authentication. */
		finish = km_auth_finish(&tee.auth, token);
		/* An ioctl errno with the same numeric value is not a TA verdict. */
		rejected = !tee.auth.poisoned && finish == -26; /* KEY_USER_NOT_AUTHENTICATED */
		ret = rejected ? 0 : -EKEYREJECTED;
		if (!tee.auth.poisoned) {
			cleanup = km_auth_abort(&tee.auth, true);
			if (cleanup)
				ret = cleanup;
		}
	}
	if (!ret && auth_cancelled)
		ret = -ECANCELED;
	cleanup = km_auth_tee_close(&tee);
	if (!ret)
		ret = cleanup;
	explicit_bzero(token, sizeof(token));
	printf("auth_key_generated=%u operation_begun=%u invalid_token_rejected=%u "
	       "finish_status=%d cleanup=%d result=%d\n",
	       generated, begun, rejected, finish, cleanup, ret);
	return ret;
}

static int save_envelope(const char *path, const uint8_t *data)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	int ret = 0;
	size_t done = 0;

	if (fd < 0)
		return error("create wrapped-key file");
	while (done < KM_ENVELOPE_SIZE) {
		ssize_t n = write(fd, data + done, KM_ENVELOPE_SIZE - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			ret = n ? error("write wrapped-key file") : -EIO;
			break;
		}
		done += n;
	}
	if (close(fd) < 0 && !ret)
		ret = error("close wrapped-key file");
	if (ret)
		unlink(path);
	return ret;
}

int main(int argc, char **argv)
{
	bool key = argc == 3 && !strcmp(argv[1], "token-key");
	struct keymaster_reply reply;
	int ret;

	if (argc == 2 && !strcmp(argv[1], "reject-invalid-token"))
		return reject_invalid_token() ? 1 : 0;
	if (!key && !(argc == 2 && !strcmp(argv[1], "lookup"))) {
		fprintf(stderr, "Usage: %s lookup | token-key OUTPUT | reject-invalid-token\n",
			argv[0]);
		return 2;
	}
	ret = keymaster_access(key, &reply);
	if (!ret && key)
		ret = save_envelope(argv[2], reply.envelope);
	explicit_bzero(reply.envelope, sizeof(reply.envelope));
	printf("keymaster_references_closed=%u wrapped_size=%u cleanup=%d result=%d\n",
	       reply.cleanup == 0, ret ? 0 : reply.wrapped_size, reply.cleanup, ret);
	return ret ? 1 : 0;
}
