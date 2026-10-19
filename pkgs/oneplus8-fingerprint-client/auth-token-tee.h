/* SPDX-License-Identifier: GPL-2.0-only */
/* Checked TEE transport for ephemeral authentication-bound operations. */
#pragma once
#include "auth-token.h"
#include "tee.h"

struct km_auth_tee {
	struct km_auth auth; /* First member: callback owner. */
	struct session session;
	struct memory memory;
};

static int km_auth_tee_send(struct km_auth *auth, uint32_t request_size)
{
	struct km_auth_tee *tee = (void *)auth;
	uint64_t
	    storage[(sizeof(struct tee_ioctl_invoke_arg) + 2 * sizeof(struct tee_ioctl_param) + 7) /
		    8] = {};
	struct tee_ioctl_invoke_arg *arg = (void *)storage;
	struct tee_ioctl_buf_data buffer = {
	    .buf_ptr = (uintptr_t)storage,
	    .buf_len = sizeof(storage),
	};
	const struct tee_ioctl_param parameters[] = {
	    {
		.attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT,
		.b = request_size,
		.c = tee->memory.id,
	    },
	    {
		.attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT,
		.a = KM_AUTH_PAGE,
		.b = KM_AUTH_PAGE,
		.c = tee->memory.id,
	    },
	};

	if (!tee->session.opened || tee->memory.size != KM_AUTH_BYTES ||
	    auth->buffer != tee->memory.data || !request_size || request_size > KM_AUTH_PAGE)
		return -EINVAL;
	arg->session = tee->session.id;
	arg->num_params = 2;
	arg->ret = UINT32_MAX;
	memcpy(arg->params, parameters, sizeof(parameters));
	if (ioctl(tee->session.fd, TEE_IOC_INVOKE, &buffer) < 0)
		return error("authentication-bound Keymaster command");
	if (arg->ret)
		return -EREMOTEIO;
	if (arg->session != tee->session.id || arg->num_params != 2 ||
	    memcmp(arg->params, parameters, sizeof(parameters)))
		return -EPROTO;
	return 0;
}

static int km_auth_tee_open(struct km_auth_tee *tee)
{
	struct session loader = {.fd = -1};
	int ret, cleanup;

	memset(tee, 0, sizeof(*tee));
	tee->session.fd = -1;
	tee->auth.send = km_auth_tee_send;
	ret = healthy_transport();
	if (!ret)
		ret = session_open(&loader, true, "keymaster64");
	if (!ret)
		ret = session_open(&tee->session, false, "keymaster64");
	cleanup = session_close(&loader);
	if (!ret)
		ret = cleanup;
	if (!ret)
		ret = memory_new(tee->session.fd, KM_AUTH_BYTES, &tee->memory);
	if (!ret)
		tee->auth.buffer = tee->memory.data;
	return ret;
}

static int km_auth_tee_close(struct km_auth_tee *tee)
{
	int ret = tee->auth.poisoned ? -EUCLEAN : 0, cleanup;

	/* Never submit another command after an uncertain transport completion. */
	if (tee->auth.operation && !tee->auth.poisoned)
		ret = km_auth_abort(&tee->auth, false);
	memory_free(&tee->memory);
	cleanup = session_close(&tee->session);
	if (!ret)
		ret = cleanup;
	if (healthy_transport())
		ret = -EHOSTDOWN;
	explicit_bzero(&tee->auth, sizeof(tee->auth));
	return ret;
}
