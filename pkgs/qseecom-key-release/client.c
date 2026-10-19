// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <libcryptsetup.h>
#include <openssl/evp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include "client-io.h"

/* Development ABI only: firmware from this exact pair was traced and tested.
 * Requalify before permitting another slot/version or a locked boot policy.
 */
static bool firmware_matches(const char *path, const char *expected)
{
	EVP_MD_CTX *ctx = NULL;
	unsigned char buffer[4096], digest[32];
	char hex[65];
	struct stat st;
	unsigned int length;
	size_t total = 0;
	ssize_t count;
	bool valid = false;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0 || fstat(fd, &st) || !S_ISBLK(st.st_mode))
		goto out;
	ctx = EVP_MD_CTX_new();
	if (!ctx || EVP_DigestInit_ex(ctx, EVP_sha256(), NULL) != 1)
		goto out;
	while ((count = read(fd, buffer, sizeof(buffer))) != 0) {
		if (count < 0) {
			if (errno == EINTR)
				continue;
			goto out;
		}
		total += count;
		if (total > 1024 * 1024 || EVP_DigestUpdate(ctx, buffer, count) != 1)
			goto out;
	}
	if (!total || EVP_DigestFinal_ex(ctx, digest, &length) != 1 || length != 32)
		goto out;
	for (size_t i = 0; i < sizeof(digest); i++)
		snprintf(hex + i * 2, 3, "%02x", digest[i]);
	valid = !strcmp(hex, expected);
out:
	EVP_MD_CTX_free(ctx);
	if (fd >= 0)
		close(fd);
	return valid;
}

static bool development_boot(void)
{
	char buffer[8192], *save, *word;
	bool slot_a = false, orange = false;
	int fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
	ssize_t size;

	if (fd < 0)
		return false;
	size = read(fd, buffer, sizeof(buffer));
	close(fd);
	if (size <= 0 || size >= (ssize_t)sizeof(buffer))
		return false;
	buffer[size] = 0;
	for (word = strtok_r(buffer, " \n", &save); word;
	     word = strtok_r(NULL, " \n", &save)) {
		if (!strncmp(word, "androidboot.slot_suffix=", sizeof("androidboot.slot_suffix=") - 1)) {
			if (slot_a || strcmp(word, "androidboot.slot_suffix=_a"))
				return false;
			slot_a = true;
		}
		if (!strncmp(word, "androidboot.verifiedbootstate=", sizeof("androidboot.verifiedbootstate=") - 1)) {
			if (orange || strcmp(word, "androidboot.verifiedbootstate=orange"))
				return false;
			orange = true;
		}
	}
	return slot_a && orange;
}

static void quiet_log(int level, const char *message, void *usrptr)
{
	(void)level;
	(void)message;
	(void)usrptr;
}

int main(int argc, char **argv)
{
	struct crypt_device *cd = NULL;
	struct stat st;
	struct rlimit core = { 0, 0 };
	unsigned char envelope[1133], *key = MAP_FAILED;
	uint32_t flags = 0;
	int envelope_fd = -1, device_fd = -1, ret = 1;
	const char *failure = "invalid arguments";
	ssize_t size;
	long page_size = sysconf(_SC_PAGESIZE);

	/* No format/rekey/delete mode and no key-output mode. */
	if (argc < 4 || argc > 7 || argv[1][0] != '/' || argv[2][0] != '/' ||
	    !argv[3][0] || strlen(argv[3]) > 127 || !isalnum((unsigned char)argv[3][0]))
		goto out;
	for (const char *p = argv[3]; *p; p++)
		if (!isalnum((unsigned char)*p) && !strchr("_.+-", *p))
			goto out;
	for (int i = 4; i < argc; i++) {
		if (!strcmp(argv[i], "--allow-discards"))
			flags |= CRYPT_ACTIVATE_ALLOW_DISCARDS;
		else if (!strcmp(argv[i], "--perf-no_read_workqueue"))
			flags |= CRYPT_ACTIVATE_NO_READ_WORKQUEUE;
		else if (!strcmp(argv[i], "--perf-no_write_workqueue"))
			flags |= CRYPT_ACTIVATE_NO_WRITE_WORKQUEUE;
		else
			goto out;
	}
	failure = "root and protected memory required";
	if (geteuid() || page_size < 33 || setrlimit(RLIMIT_CORE, &core) ||
	    prctl(PR_SET_DUMPABLE, 0) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
		goto out;
	alarm(60);
	key = mmap(NULL, page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (key == MAP_FAILED || mlock(key, page_size) || madvise(key, page_size, MADV_DONTDUMP))
		goto out;
	failure = "unsupported boot state or firmware";
	if (!development_boot() ||
	    !firmware_matches("/dev/disk/by-partlabel/keymaster_a",
		"cffa195a6b2ec30774f343b6b9f6e8058449f2194b85dc2349e55105993ac260") ||
	    !firmware_matches("/dev/disk/by-partlabel/cmnlib64_a",
		"b776775e1141e9dd5eaf17dc013e71529af62941af085c8c808f9e200aa7da35"))
		goto out;
	failure = "invalid envelope file";
	envelope_fd = open(argv[1], O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (envelope_fd < 0 || fstat(envelope_fd, &st) || !S_ISREG(st.st_mode) ||
	    st.st_uid || (st.st_mode & 022) || st.st_size < 108 || st.st_size > 1132)
		goto out;
	size = read(envelope_fd, envelope, sizeof(envelope));
	if (size != st.st_size)
		goto out;
	close(envelope_fd);
	envelope_fd = -1;
	failure = "invalid LUKS2 source";
	crypt_set_log_callback(NULL, quiet_log, NULL);
	if (crypt_init(&cd, argv[2]) < 0)
		goto out;
	crypt_set_log_callback(cd, quiet_log, NULL);
	if (crypt_load(cd, CRYPT_LUKS2, NULL) < 0)
		goto out;
	/* Refuse pre-existing mappings, even if a provider retry sees one. */
	if (crypt_status(NULL, argv[3]) != CRYPT_INACTIVE)
		goto out;
	failure = "key-release device unavailable";
	device_fd = open("/dev/qcom-keymaster-release", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (device_fd < 0 || fstat(device_fd, &st) || !S_ISCHR(st.st_mode) ||
	    st.st_uid || (st.st_mode & 077))
		goto out;
	failure = "hardware key release failed";
	if (qkm_read_key(device_fd, envelope, size, key))
		goto out;
	close(device_fd);
	device_fd = -1;
	failure = "LUKS activation failed";
	if (crypt_activate_by_passphrase(cd, argv[3], CRYPT_ANY_SLOT,
				 (const char *)key, 32, flags) < 0)
		goto out;
	ret = 0;
out:
	if (key != MAP_FAILED) {
		explicit_bzero(key, page_size);
		munlock(key, page_size);
		munmap(key, page_size);
	}
	explicit_bzero(envelope, sizeof(envelope));
	if (device_fd >= 0)
		close(device_fd);
	if (envelope_fd >= 0)
		close(envelope_fd);
	crypt_free(cd);
	if (ret)
		fprintf(stderr, "qcom-keymaster-luks-open: %s\n", failure);
	return ret;
}
