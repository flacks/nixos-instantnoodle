// SPDX-License-Identifier: GPL-2.0-only
#include <fcntl.h>
#include <linux/tee.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include "protocol.h"
#include "control.h"

#include "tee.h"
#include "keymaster.h"
#include "gatekeeper.h"
#include "credential-io.h"
#include "auth-token-tee.h"
#include "auth-proof.h"

static volatile sig_atomic_t cancelled;

static void cancel_requested(int signal)
{
	(void)signal;
	cancelled = 1;
}

static int install_cancellation(void)
{
	struct sigaction action = {.sa_handler = cancel_requested};

	cancelled = 0;
	sigemptyset(&action.sa_mask);
	/* Do not interrupt a secure-world transaction with a userspace teardown.
	 * The ioctl completes first; command boundaries below observe cancellation.
	 */
	action.sa_flags = SA_RESTART;
	if (sigaction(SIGTERM, &action, NULL) || sigaction(SIGINT, &action, NULL) ||
	    sigaction(SIGPIPE, &action, NULL))
		return error("install cancellation handler");
	return 0;
}

static int invoke(struct session *s, struct memory *memory, const struct g5_command *c)
{
	uint64_t
	    storage[(sizeof(struct tee_ioctl_invoke_arg) + 4 * sizeof(struct tee_ioctl_param) + 7) /
		    8] = {};
	struct tee_ioctl_invoke_arg *arg = (void *)storage;
	struct tee_ioctl_buf_data buf = {.buf_ptr = (uintptr_t)storage, .buf_len = sizeof(storage)};
	arg->session = s->id;
	arg->num_params = 4;
	arg->ret = UINT32_MAX;
	arg->params[0] = (struct tee_ioctl_param){
	    .attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT, .b = G5_OUTER, .c = memory->id};
	/* Exact alias, as in the installed HAL and the successful kernel probe. */
	arg->params[1] = (struct tee_ioctl_param){
	    .attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT, .b = G5_OUTER, .c = memory->id};
	arg->params[2] =
	    (struct tee_ioctl_param){.attr = TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INPUT, .a = 0, .b = 4};
	arg->params[3] =
	    (struct tee_ioctl_param){.attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT,
				     .a = G5_PAGE,
				     .b = c == &g5_quality_command ? G5_QUALITY_BUFFER : G5_PAGE,
				     .c = memory->id};
	if (ioctl(s->fd, TEE_IOC_INVOKE, &buf) < 0)
		return error(c->name);
	if (arg->ret)
		return -EREMOTEIO;
	return g5_status(memory->data, c);
}
static int report_command(const struct g5_command *c, struct memory *memory, int ret)
{
	printf("command=%s result=%d\n", c->name, ret);
	if (c == &g5_enroll_command && ret == G5_ENROLL_FULL)
		puts("enrollment_storage_full=1");
	if (ret) {
		const uint8_t *data = memory->data;

		fprintf(stderr, "outer_status=%u command_status=%u\n", g5_get32(data + 28),
			g5_get32(data + G5_PAGE + 12));
	}
	return ret;
}
static int command(struct session *s, struct memory *memory, unsigned step,
		   struct g5_result *result)
{
	struct timespec now;
	if (cancelled)
		return -ECANCELED;
	if (clock_gettime(CLOCK_REALTIME, &now))
		return error("read time");
	int ret = g5_prepare(memory->data, memory->size, step,
			     (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000, result);
	if (ret)
		return ret;
	const struct g5_command *c = g5_select(step, result);
	if (c == &g5_match_command) {
		if (clock_gettime(CLOCK_MONOTONIC, &now))
			return error("read matching time");
		g5_put64((uint8_t *)memory->data + G5_PAGE + 0xa8,
			 (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000);
	}
	result->serial++;
	ret = invoke(s, memory, c);
	if (!ret)
		ret = g5_validate(memory->data, memory->size, step, result);
	if (!ret)
		result->succeeded++;
	return report_command(c, memory, ret);
}
static const char hbm_path[] = "/sys/kernel/debug/ae94000.dsi.0/fingerprint_hbm";

static int illumination_state(void)
{
	char value[4] = {};
	int fd = open(hbm_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return error("open illumination state");
	ssize_t n = read(fd, value, sizeof(value));
	int ret = n < 0 ? error("read illumination state") : 0;
	close(fd);
	if (ret)
		return ret;
	if (n != 2 || value[1] != '\n' || (value[0] != '0' && value[0] != '1'))
		return -EPROTO;
	return value[0] - '0';
}

static int illumination_set(bool enable)
{
	int fd = open(hbm_path, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return error("open illumination control");
	ssize_t n = write(fd, enable ? "1\n" : "0\n", 2);
	int ret = n < 0 ? error("set illumination") : n == 2 ? 0 : -EIO;
	close(fd);
	return ret;
}

static int illuminated_commands(struct session *session, struct memory *memory, unsigned step,
				unsigned count, struct g5_result *result)
{
	if (cancelled)
		return -ECANCELED;
	int ret = illumination_state();
	if (ret)
		return ret < 0 ? ret : -EBUSY;
	ret = illumination_set(true);
	if (ret == -EBUSY)
		return ret;
	if (!ret) {
		for (unsigned i = 0; i < count && !ret; i++)
			ret = command(session, memory, step + i, result);
		if (!ret && illumination_state() != 1)
			ret = -ETIME;
	}
	/* Restore even after a partial enable or failed command; kernel timeout is a fallback. */
	int release = illumination_set(false);
	if (!ret)
		ret = release;
	if (ret) {
		result->quality_valid = false;
		result->match_valid = false;
	}
	return ret;
}
static int key_command(struct session *session, struct memory *memory, struct g5_result *result)
{
	struct keymaster_reply reply;
	int ret = keymaster_access(true, &reply);

	if (!ret) {
		memcpy(result->key_envelope, reply.envelope, sizeof(result->key_envelope));
		ret = command(session, memory, 5, result);
	}
	explicit_bzero(&reply, sizeof(reply));
	explicit_bzero(result->key_envelope, sizeof(result->key_envelope));
	return ret;
}

static int session_control(struct session *session, struct memory *memory, struct g5_result *result,
			   const struct g5_command *c)
{
	struct timespec now;
	if (cancelled && c == &g5_save_command)
		return -ECANCELED;
	if ((!result->enrollment_authorized &&
	     !((result->match_requested || result->deletion_requested) &&
	       result->authentication_started && c == &g5_cancel_command)) ||
	    memory->size < G5_BYTES)
		return -EINVAL;
	if (clock_gettime(CLOCK_REALTIME, &now))
		return error("read time");
	g5_packet(memory->data, memory->size, c, result->serial++,
		  (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
	if (c == &g5_save_command) {
		uint8_t *p = (uint8_t *)memory->data + G5_PAGE;
		g5_put32(p + 28, result->group);
		g5_put32(p + 32, result->finger_id);
	}
	int ret = invoke(session, memory, c);
	if (!ret)
		result->succeeded++;
	return report_command(c, memory, ret);
}

/* One explicit action per line; timeout and EOF cancel rather than save. */
static int enrollment_action(char action[16], time_t deadline)
{
	for (unsigned used = 0; used < 15; used++) {
		struct timespec now;
		if (cancelled)
			return -ECANCELED;
		if (clock_gettime(CLOCK_MONOTONIC, &now))
			return error("read enrollment deadline");
		if (now.tv_sec >= deadline)
			return -ETIMEDOUT;
		struct pollfd fd = {.fd = STDIN_FILENO, .events = POLLIN};
		int ready = poll(&fd, 1, (deadline - now.tv_sec) * 1000);
		if (ready < 0)
			return cancelled ? -ECANCELED : error("wait for enrollment action");
		if (!ready)
			return -ETIMEDOUT;
		ssize_t size = read(STDIN_FILENO, action + used, 1);
		if (size < 0)
			return error("read enrollment action");
		if (!size)
			return -ECANCELED;
		if (action[used] == '\n') {
			action[used] = 0;
			return 0;
		}
		if (!action[used])
			return -EINVAL;
	}
	return -EMSGSIZE;
}

static int enrollment_session(struct session *session, struct memory *memory,
			      struct g5_result *result)
{
	struct timespec now;
	if (clock_gettime(CLOCK_MONOTONIC, &now))
		return error("start enrollment deadline");
	time_t deadline = now.tv_sec + 600;
	unsigned samples = 0, attempts = 0;
	uint32_t finger = 0;
	bool saved = false;
	int ret;
	puts("enrollment_ready=1 commands=sample,save,cancel timeout_seconds=600");
	fflush(stdout);
	for (;;) {
		char action[16];
		ret = enrollment_action(action, deadline);
		if (ret || !strcmp(action, "cancel"))
			break;
		if (!strcmp(action, "save")) {
			if (!samples || !result->sample_valid || result->remaining) {
				ret = -ENODATA;
				break;
			}
			ret = session_control(session, memory, result, &g5_save_command);
			printf("template_save_submitted=1 result=%d\n", ret);
			saved = !ret;
			break;
		}
		if (strcmp(action, "sample") || attempts >= 96 || (samples && !result->remaining)) {
			ret = -EINVAL;
			break;
		}
		result->completed = 9;
		result->sample_valid = false;
		attempts++;
		ret = illuminated_commands(session, memory, 9, 2, result);
		if (!ret)
			ret = command(session, memory, 11, result);
		if (ret == G5_ENROLL_DUPLICATE || ret == G5_ENROLL_AREA ||
		    ret == G5_ENROLL_QUALITY) {
			const char *reason = ret == G5_ENROLL_DUPLICATE ? "duplicate"
					     : ret == G5_ENROLL_AREA	? "area"
									: "quality";

			printf("enrollment_retry=%u reason=%s status=%u accepted_samples=%u "
			       "remaining=%d\n",
			       attempts, reason, ret, samples, samples ? result->remaining : -1);
			fflush(stdout);
			continue;
		}
		if (ret)
			break;
		if (!result->finger_id || (samples && result->finger_id != finger)) {
			ret = -EPROTO;
			break;
		}
		finger = result->finger_id;
		samples++;
		/* Let the backend journal this identity before it authorizes saving. */
		if (!result->remaining)
			printf("enrollment_candidate=1 finger_id=%u\n", finger);
		printf("enrollment_sample=%u remaining=%u part_status_1=%u part_status_2=%u\n",
		       samples, result->remaining, result->sample_part_status[0],
		       result->sample_part_status[1]);
		fflush(stdout);
	}
	int finish = healthy_transport();
	if (!finish && !saved)
		finish = session_control(session, memory, result, &g5_cancel_command);
	if (!finish)
		finish = session_control(session, memory, result, &g5_post_enroll_command);
	if (!ret)
		ret = finish;
	printf("enrollment_samples=%u template_saved=%u finish=%d result=%d\n", samples, saved,
	       finish, ret);
	return ret;
}

int main(int argc, char **argv)
{
	bool inventory = argc == 3 && !strcmp(argv[1], "inventory");
	bool verify = argc == 5 && !strcmp(argv[1], "verify-token-sample");
	bool match = verify || (argc == 4 && !strcmp(argv[1], "match-sample"));
	enum km_proof_mode proof = KM_PROOF_VALID;
	bool deletion = argc == 4 && !strcmp(argv[1], "delete-template");
	bool interactive = argc == 5 && !strcmp(argv[1], "enrollment-session");
	bool sample = interactive || (argc == 5 && !strcmp(argv[1], "enrollment-sample"));
	bool authorize = sample || (argc == 5 && !strcmp(argv[1], "authorize-enrollment"));
	uint64_t user = 0, finger = 0;
	if ((!authorize && !inventory && !match && !deletion &&
	     (argc != 2 || (strcmp(argv[1], "initialize") && strcmp(argv[1], "capture") &&
			    strcmp(argv[1], "quality") && strcmp(argv[1], "token-key") &&
			    strcmp(argv[1], "power-off")))) ||
	    ((authorize || inventory || match || deletion) &&
	     (number(argv[2], &user) || user < GK_USER_BASE || user >= GK_USER_LIMIT)) ||
	    (deletion && (number(argv[3], &finger) || !finger || finger >= UINT32_MAX)) ||
	    (verify && km_proof_mode(argv[4], &proof))) {
		fprintf(
		    stderr,
		    "Usage: %s initialize|capture|quality|token-key|power-off\n"
		    "       %s authorize-enrollment|enrollment-sample|enrollment-session "
		    "USER_ID SECRET_FILE HANDLE_FILE\n"
		    "       %s inventory USER_ID\n"
		    "       %s match-sample USER_ID HANDLE_FILE\n"
		    "       %s verify-token-sample USER_ID HANDLE_FILE valid|mac|identity|stale\n"
		    "       %s delete-template USER_ID FINGER_ID\n",
		    argv[0], argv[0], argv[0], argv[0], argv[0], argv[0]);
		return 2;
	}
	uint8_t secret[GK_SECRET_MAX] = {}, handle[GK_HANDLE_SIZE] = {};
	size_t secret_size = 0, handle_size = 0;
	struct session loader = {.fd = -1}, client = {.fd = -1};
	struct memory memory = {};
	struct km_auth_tee authentication;
	bool auth_opened = false, proof_passed = false;
	int proof_verdict = -EINPROGRESS;
	struct g5_result result = {.quality_requested = !strcmp(argv[1], "quality"),
				   .key_requested = !strcmp(argv[1], "token-key"),
				   .enrollment_requested = authorize,
				   .sample_requested = sample,
				   .inventory_requested = inventory,
				   .match_requested = match,
				   .deletion_requested = deletion,
				   .delete_finger = finger,
				   .group = user};
	bool release_only = !strcmp(argv[1], "power-off");
	unsigned steps = !strcmp(argv[1], "capture") ? 7 : 5;
	if (result.quality_requested || result.key_requested)
		steps = 6;
	if (authorize)
		steps = interactive ? 9 : sample ? 13 : 10;
	if (inventory)
		steps = 11;
	if (match || deletion)
		steps = 13;
	int ret = install_cancellation(), cleanup = 0, board = -1;
	if (!ret && match) {
		const struct rlimit core = {0, 0};
		if (setrlimit(RLIMIT_CORE, &core))
			ret = error("disable authentication core dumps");
	}
	if (!ret)
		ret = healthy_transport();
	if (ret)
		goto out;
	if (authorize) {
		ret = read_private(argv[3], secret, sizeof(secret), &secret_size);
		if (!ret)
			ret = read_private(argv[4], handle, sizeof(handle), &handle_size);
		if (ret || handle_size != sizeof(handle)) {
			ret = ret ? ret : -EINVAL;
			goto out;
		}
	}
	if (match) {
		ret = read_private(argv[3], handle, sizeof(handle), &handle_size);
		if (!ret && (handle_size != sizeof(handle) || handle[0] > 2 || handle[57] != 1))
			ret = -EPROTO;
		if (!ret) {
			/* AOSP password_handle_t: packed version, secure user ID, flags, salt. */
			result.secure_user_id = g5_get64(handle + 1);
			ret = km_auth_tee_open(&authentication);
			auth_opened = true; /* Failed opens still require cleanup. */
			if (!ret && !cancelled)
				ret = km_auth_generate(&authentication.auth, result.secure_user_id);
			if (!ret && !cancelled)
				ret = km_auth_begin(&authentication.auth);
			if (cancelled)
				ret = -ECANCELED;
			result.operation_id = authentication.auth.operation;
			if (!ret && (!result.operation_id || !result.secure_user_id))
				ret = -ENODATA;
		}
		explicit_bzero(handle, sizeof(handle));
		if (ret)
			goto out;
	}
	board = open("/dev/oneplus8-fingerprint-power", O_RDWR | O_CLOEXEC);
	if (board < 0) {
		ret = error("open sensor power");
		goto out;
	}
	if (release_only)
		goto out;
	if (ioctl(board, ONEPLUS8_FP_POWER_ON, 0UL) < 0) {
		ret = error("sensor power on");
		goto out;
	}
	if ((ret = session_open(&loader, true, "gfp9608")))
		goto out;
	if ((ret = session_open(&client, false, "gfp9608")))
		goto out;
	/* The client now owns the reference that keeps the application loaded. */
	if ((ret = session_close(&loader)))
		goto out;
	if ((ret = memory_new(client.fd, g5_buffer_size(&result), &memory)))
		goto out;
	for (unsigned step = 0; step < steps; step++) {
		if (cancelled) {
			ret = -ECANCELED;
			break;
		}
		if (deletion && step == 10 && !g5_has_finger(&result, result.delete_finger)) {
			result.deletion_valid = true; /* Already absent: never send delete-all. */
			break;
		}
		if ((result.key_requested || authorize || inventory || match || deletion) &&
		    step == 5)
			ret = key_command(&client, &memory, &result);
		else if (authorize && step == 8) {
			struct gatekeeper_reply reply;
			ret = gatekeeper_access(false, user, result.challenge, secret, secret_size,
						handle, &reply);
			printf("gatekeeper_status=%d cleanup=%d result=%d\n", reply.status,
			       reply.cleanup, ret);
			if (!ret) {
				memcpy(result.token, reply.data, sizeof(result.token));
				result.token_ready = true;
				ret = command(&client, &memory, step, &result);
			}
			explicit_bzero(&reply, sizeof(reply));
			explicit_bzero(result.token, sizeof(result.token));
			result.token_ready = false;
		} else if (sample && step == 9) {
			ret = illuminated_commands(&client, &memory, step, 2, &result);
			step++; /* Capture preparation and frame read were submitted together. */
		} else if (match && step == 10) {
			ret = result.finger_count
				  ? illuminated_commands(&client, &memory, step, 2, &result)
				  : -ENODATA;
			step++;
		} else if (result.quality_requested && step == 5)
			ret = illuminated_commands(&client, &memory, step, 1, &result);
		else
			ret = command(&client, &memory, step, &result);
		if (ret)
			break;
		if (step == 4 && result.flags != 1) {
			ret = -ENODATA;
			break;
		}
	}
	if ((match || deletion) && result.authentication_started) {
		int finish = healthy_transport();
		if (!finish)
			finish = session_control(&client, &memory, &result, &g5_cancel_command);
		if (!ret)
			ret = finish;
	}
	if (!ret && match) {
		if (cancelled)
			ret = -ECANCELED;
		else if (!result.match_valid)
			ret = -EPROTO;
		else
			ret = km_proof_finish(&authentication.auth, result.token, proof,
					      &proof_verdict);
		proof_passed = !ret;
	}
	if (!ret && interactive) {
		/* Authorization is complete; only the trusted app needs to retain it. */
		explicit_bzero(secret, sizeof(secret));
		explicit_bzero(handle, sizeof(handle));
		explicit_bzero(memory.data, memory.size);
		ret = enrollment_session(&client, &memory, &result);
	}
out:
	if (cancelled && !ret)
		ret = -ECANCELED;
	explicit_bzero(secret, sizeof(secret));
	explicit_bzero(handle, sizeof(handle));
	explicit_bzero(result.token, sizeof(result.token));
	/* TEE uses private TZ copies. User pages can be wiped even after a
	 * transport error; kernel-owned uncertain resources remain retained.
	 */
	memory_free(&memory);
	cleanup = session_close(&client);
	if (session_close(&loader))
		cleanup = -EIO;
	if (auth_opened) {
		int auth_cleanup = km_auth_tee_close(&authentication);
		if (!cleanup)
			cleanup = auth_cleanup;
	}
	if (board >= 0) {
		if (healthy_transport())
			cleanup = -EHOSTDOWN;
		if (!cleanup && ioctl(board, ONEPLUS8_FP_POWER_OFF, 0UL) < 0)
			cleanup = error("sensor power off");
		close(board);
	}
	if (cleanup)
		fprintf(stderr, "Sensor resources may remain owned; inspect transport state before "
				"further commands.\n");
	if (cancelled)
		ret = -ECANCELED;
	printf("completed=%u algorithm_flags=%u cleanup=%d result=%d\n", result.succeeded,
	       result.flags, cleanup, ret);
	if (!ret && !cleanup && result.policy_valid)
		printf("auth_token_required=%u minimum_image_quality=%u minimum_valid_area=%u\n",
		       result.auth_token_required, result.minimum_image_quality,
		       result.minimum_valid_area);
	if (!ret && !cleanup && result.quality_valid)
		printf("quality_metric_1=%u quality_metric_2=%u suspected_fake=%u\n",
		       result.quality_metric_1, result.quality_metric_2, result.suspected_fake);
	if (!ret && !cleanup && result.key_valid)
		puts("fingerprint_token_key_accepted=1");
	if (!ret && !cleanup && result.enrollment_authorized)
		puts("fingerprint_enrollment_authorized=1");
	if (!ret && !cleanup && result.sample_valid)
		printf("enrollment_sample_accepted=1 finger_id=%u remaining=%u part_status_1=%u "
		       "part_status_2=%u\n",
		       result.finger_id, result.remaining, result.sample_part_status[0],
		       result.sample_part_status[1]);
	if (!ret && !cleanup && result.inventory_valid && result.authenticator_valid) {
		printf("template_count=%u authenticator_id_present=%u\n", result.finger_count,
		       result.authenticator_id != 0);
		for (unsigned i = 0; i < result.finger_count; i++)
			printf("template_finger_id=%u\n", result.fingers[i]);
	}
	if (!ret && !cleanup && result.match_valid && proof_passed && !verify)
		printf("fingerprint_matched=1 finger_id=%u token_fields_valid=1 "
		       "token_hmac_present=1 token_hmac_verified=1\n",
		       result.finger_id);
	if (!ret && !cleanup && result.deletion_valid)
		printf("fingerprint_deleted=1 finger_id=%u already_absent=%u\n",
		       result.delete_finger, !result.deletion_acknowledged);
	if (verify)
		printf("token_proof_mode=%s keymaster_verdict=%d token_proof_passed=%u "
		       "token_hmac_verified=%u cleanup=%d\n",
		       argv[4], proof_verdict, !ret && !cleanup && proof_passed,
		       !ret && !cleanup && proof_passed && proof == KM_PROOF_VALID, cleanup);
	if (match && !verify) {
		const char *outcome = "error";
		if (!cleanup) {
			if (ret == -ECANCELED)
				outcome = "cancelled";
			else if (!ret && result.match_valid && proof_passed)
				outcome = "match";
			else if (ret == G5_MATCH_NONE)
				outcome = "no-match";
			else if (ret == G5_MATCH_AREA || ret == G5_MATCH_QUALITY)
				outcome = "retry-quality";
		}
		printf("fingerprint_result=%s cleanup=%d\n", outcome, cleanup);
	}
	return ret || cleanup ? 1 : 0;
}
