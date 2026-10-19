// SPDX-License-Identifier: GPL-2.0-only
#ifndef ONEPLUS8_KEYMASTER_H
#define ONEPLUS8_KEYMASTER_H
#include "tee.h"

enum { KM_ENVELOPE_SIZE = 256, KM_RESPONSE_OFFSET = 64 };

static uint32_t km_get32(const uint8_t *data)
{
	return data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

static void km_put32(uint8_t *data, uint32_t value)
{
	for (unsigned i = 0; i < 4; i++)
		data[i] = value >> (8 * i);
}

/* Installed command 0x205: an envelope for the configured fingerprint TA. */
static int token_key(struct session *session, struct memory *memory,
		     uint8_t envelope[KM_ENVELOPE_SIZE], uint32_t *wrapped_size)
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
	uint8_t *response = request + KM_RESPONSE_OFFSET;

	memset(memory->data, 0, memory->size);
	km_put32(request, 0x205);
	km_put32(request + 4, 2); /* Fingerprint authenticator, not Gatekeeper. */
	arg->session = session->id;
	arg->num_params = 2;
	arg->ret = UINT32_MAX;
	arg->params[0] = (struct tee_ioctl_param){
		.attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT,
		.b = 8,
		.c = memory->id,
	};
	arg->params[1] = (struct tee_ioctl_param){
		.attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT,
		.a = KM_RESPONSE_OFFSET,
		.b = KM_ENVELOPE_SIZE,
		.c = memory->id,
	};
	if (ioctl(session->fd, TEE_IOC_INVOKE, &buf) < 0)
		return error("request wrapped token key");
	if (arg->ret)
		return -EREMOTEIO;
	int32_t status = (int32_t)km_get32(response);
	if (status) {
		fprintf(stderr, "Keymaster status=%d\n", status);
		return -EREMOTEIO;
	}
	uint32_t offset = km_get32(response + 4);
	uint32_t size = km_get32(response + 8);
	if (offset != 12 || !size || size > KM_ENVELOPE_SIZE - offset)
		return -EPROTO;
	memcpy(envelope, response, offset + size);
	*wrapped_size = size;
	return 0;
}

struct keymaster_reply {
	uint8_t envelope[KM_ENVELOPE_SIZE];
	uint32_t wrapped_size;
	int cleanup;
};

/* The fingerprint recipient must remain loaded throughout this exchange. */
static int keymaster_access(bool key, struct keymaster_reply *reply)
{
	struct session loader = { .fd = -1 }, client = { .fd = -1 };
	struct memory memory = {};
	int ret = healthy_transport();

	memset(reply, 0, sizeof(*reply));
	if (ret)
		goto out;
	ret = session_open(&loader, true, "keymaster64");
	if (ret)
		goto out;
	ret = session_open(&client, false, "keymaster64");
	if (ret)
		goto out;
	ret = session_close(&loader);
	if (ret || !key)
		goto out;
	ret = memory_new(client.fd, 4096, &memory);
	if (!ret)
		ret = token_key(&client, &memory, reply->envelope, &reply->wrapped_size);
out:
	memory_free(&memory);
	reply->cleanup = session_close(&client);
	if (session_close(&loader))
		reply->cleanup = -EIO;
	if (healthy_transport())
		reply->cleanup = -EHOSTDOWN;
	if (ret || reply->cleanup) {
		explicit_bzero(reply->envelope, sizeof(reply->envelope));
		reply->wrapped_size = 0;
	}
	return ret ? ret : reply->cleanup;
}

#endif
