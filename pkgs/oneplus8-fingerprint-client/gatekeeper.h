// SPDX-License-Identifier: GPL-2.0-only
#ifndef ONEPLUS8_GATEKEEPER_H
#define ONEPLUS8_GATEKEEPER_H
#include "tee.h"

enum {
	GK_HANDLE_SIZE = 58,
	GK_TOKEN_SIZE = 69,
	GK_SECRET_MAX = 64,
	GK_RESPONSE_OFFSET = 1024,
	GK_RESPONSE_SIZE = 128,
	GK_USER_BASE = 2000000,
	GK_USER_LIMIT = 3000000,
};

struct gatekeeper_reply {
	uint8_t data[GK_TOKEN_SIZE];
	size_t size;
	int32_t status;
	int cleanup;
	bool submitted;
};

static uint32_t gk_get32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void gk_put32(uint8_t *p, uint32_t value)
{
	for (unsigned int i = 0; i < 4; i++)
		p[i] = value >> (8 * i);
}

static void gk_put64(uint8_t *p, uint64_t value)
{
	for (unsigned int i = 0; i < 8; i++)
		p[i] = value >> (8 * i);
}

static int gatekeeper_transfer(struct session *session, struct memory *memory, bool enroll,
			       uint32_t user, uint64_t challenge, const uint8_t *secret,
			       size_t secret_size, const uint8_t *handle,
			       struct gatekeeper_reply *reply)
{
	uint64_t storage[(sizeof(struct tee_ioctl_invoke_arg) + 2 * sizeof(struct tee_ioctl_param) +
			  7) /
			 8] = {};
	struct tee_ioctl_invoke_arg *arg = (void *)storage;
	struct tee_ioctl_buf_data buf = {
		.buf_ptr = (uintptr_t)storage,
		.buf_len = sizeof(storage),
	};
	uint8_t *request = memory->data;
	uint8_t *response = request + GK_RESPONSE_OFFSET;
	size_t secret_offset = enroll ? 32 : 32 + GK_HANDLE_SIZE;

	memset(memory->data, 0, memory->size);
	gk_put32(request, enroll ? 0x1001 : 0x1002);
	gk_put32(request + 4, user);
	if (!enroll) {
		gk_put64(request + 8, challenge);
		gk_put32(request + 16, 32);
		gk_put32(request + 20, GK_HANDLE_SIZE);
		memcpy(request + 32, handle, GK_HANDLE_SIZE);
	}
	gk_put32(request + 24, secret_offset);
	gk_put32(request + 28, secret_size);
	memcpy(request + secret_offset, secret, secret_size);
	arg->session = session->id;
	arg->num_params = 2;
	arg->ret = UINT32_MAX;
	arg->params[0] = (struct tee_ioctl_param){
		.attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT,
		.b = secret_offset + secret_size,
		.c = memory->id,
	};
	arg->params[1] = (struct tee_ioctl_param){
		.attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT,
		.a = GK_RESPONSE_OFFSET,
		.b = GK_RESPONSE_SIZE,
		.c = memory->id,
	};
	reply->submitted = true;
	/* Credential operations must not be replayed after an uncertain ioctl. */
	if (ioctl(session->fd, TEE_IOC_INVOKE, &buf) < 0)
		return error("Gatekeeper credential command");
	if (arg->ret)
		return -EREMOTEIO;
	reply->status = (int32_t)gk_get32(response);
	if (reply->status)
		return -EREMOTEIO;
	size_t expected = enroll ? GK_HANDLE_SIZE : GK_TOKEN_SIZE;
	if (gk_get32(response + 4) != 12 || gk_get32(response + 8) != expected)
		return -EPROTO;
	if (!enroll) {
		uint8_t encoded_challenge[8];
		static const uint8_t password_authenticator[] = { 0, 0, 0, 1 };
		const uint8_t *token = response + 12;

		gk_put64(encoded_challenge, challenge);
		/* Packed Android HAT: version, LE challenge, IDs, BE authenticator type. */
		if (token[0] || memcmp(token + 1, encoded_challenge, 8) ||
		    memcmp(token + 25, password_authenticator, sizeof(password_authenticator)))
			return -EPROTO;
	}
	memcpy(reply->data, response + 12, expected);
	reply->size = expected;
	return 0;
}

static int gatekeeper_access(bool enroll, uint32_t user, uint64_t challenge, const uint8_t *secret,
			     size_t secret_size, const uint8_t *handle,
			     struct gatekeeper_reply *reply)
{
	struct session loader = { .fd = -1 }, client = { .fd = -1 };
	struct memory memory = {};
	int ret;

	memset(reply, 0, sizeof(*reply));
	if (user < GK_USER_BASE || user >= GK_USER_LIMIT || !secret || !secret_size ||
	    secret_size > GK_SECRET_MAX || (!enroll && !handle))
		return -EINVAL;
	ret = healthy_transport();
	if (ret)
		goto out;
	ret = session_open(&loader, true, "keymaster64");
	if (ret)
		goto out;
	ret = session_open(&client, false, "keymaster64");
	if (ret)
		goto out;
	ret = session_close(&loader);
	if (ret)
		goto out;
	ret = memory_new(client.fd, 4096, &memory);
	if (!ret)
		ret = gatekeeper_transfer(&client, &memory, enroll, user, challenge, secret,
					  secret_size, handle, reply);
out:
	memory_free(&memory);
	reply->cleanup = session_close(&client);
	if (session_close(&loader))
		reply->cleanup = -EIO;
	if (healthy_transport())
		reply->cleanup = -EHOSTDOWN;
	if (ret || reply->cleanup) {
		explicit_bzero(reply->data, sizeof(reply->data));
		reply->size = 0;
	}
	return ret ? ret : reply->cleanup;
}
#endif
