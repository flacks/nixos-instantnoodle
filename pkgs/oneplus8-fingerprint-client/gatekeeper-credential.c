// SPDX-License-Identifier: GPL-2.0-only
/* Legacy Gatekeeper credential operations in a separate Linux user namespace. */
#include "gatekeeper.h"
#include "credential-io.h"

static int write_result(int fd, const uint8_t *data, size_t size)
{
	while (size) {
		ssize_t n = write(fd, data, size);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return n < 0 ? error("save credential result") : -EIO;
		data += n;
		size -= n;
	}
	if (fsync(fd))
		return error("sync credential result");
	return 0;
}

int main(int argc, char **argv)
{
	bool enroll = argc == 5 && !strcmp(argv[1], "enroll");
	bool verify = argc == 7 && !strcmp(argv[1], "verify");
	uint8_t secret[GK_SECRET_MAX] = {}, handle[GK_HANDLE_SIZE] = {};
	struct gatekeeper_reply reply = {};
	uint64_t user, challenge = 0;
	size_t secret_size = 0, handle_size = 0;
	int ret, output = -1;

	if ((!enroll && !verify) || number(argv[2], &user) || user < GK_USER_BASE ||
	    user >= GK_USER_LIMIT || (verify && number(argv[3], &challenge))) {
		fprintf(stderr,
			"Usage: %s enroll USER_ID SECRET_FILE NEW_HANDLE_FILE\n"
			"       %s verify USER_ID CHALLENGE SECRET_FILE HANDLE_FILE NEW_TOKEN_FILE\n"
			"USER_ID must be in the Linux range [%u, %u).\n",
			argv[0], argv[0], GK_USER_BASE, GK_USER_LIMIT);
		return 2;
	}
	ret = read_private(argv[enroll ? 3 : 4], secret, sizeof(secret), &secret_size);
	if (!ret && verify) {
		ret = read_private(argv[5], handle, sizeof(handle), &handle_size);
		if (!ret && handle_size != sizeof(handle))
			ret = -EINVAL;
	}
	if (ret)
		goto out;
	/* Reserve the result before changing secure state. Never overwrite or auto-retry. */
	output = open(argv[enroll ? 4 : 6], O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
		      0600);
	if (output < 0) {
		ret = error("reserve credential result");
		goto out;
	}
	ret = gatekeeper_access(enroll, user, challenge, secret, secret_size, handle, &reply);
	if (!ret)
		ret = write_result(output, reply.data, reply.size);
	/* Keep an empty/partial file on failure as an explicit uncertain-operation marker. */
	if (close(output) < 0 && !ret)
		ret = error("close credential result");
out:
	explicit_bzero(secret, sizeof(secret));
	explicit_bzero(handle, sizeof(handle));
	explicit_bzero(reply.data, sizeof(reply.data));
	printf("gatekeeper_submitted=%u status=%d result_size=%zu cleanup=%d result=%d\n",
	       reply.submitted, reply.status, ret ? 0 : reply.size, reply.cleanup, ret);
	return ret ? 1 : 0;
}
