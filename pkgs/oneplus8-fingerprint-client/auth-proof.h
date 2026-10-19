/* SPDX-License-Identifier: GPL-2.0-only */
/* Diagnostic modes never substitute rejection for authentication success. */
#pragma once
#include "auth-token.h"

enum km_proof_mode { KM_PROOF_VALID, KM_PROOF_MAC, KM_PROOF_IDENTITY, KM_PROOF_STALE };

static int km_proof_mode(const char *name, enum km_proof_mode *mode)
{
	static const char *const names[] = {"valid", "mac", "identity", "stale"};

	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (!strcmp(name, names[i])) {
			*mode = i;
			return 0;
		}
	}
	return -EINVAL;
}

static int km_proof_finish(struct km_auth *auth, const uint8_t original[KM_AUTH_TOKEN_BYTES],
			   enum km_proof_mode mode, int *verdict)
{
	uint8_t token[KM_AUTH_TOKEN_BYTES];
	uint64_t previous = auth->operation;
	int ret = 0, cleanup;

	*verdict = -EINPROGRESS;
	if (mode > KM_PROOF_STALE || !previous || previous == UINT64_MAX ||
	    km_auth_get64(original + 1) != previous)
		return -EINVAL;
	memcpy(token, original, sizeof(token));
	if (mode == KM_PROOF_MAC)
		token[37] ^= 1;
	else if (mode == KM_PROOF_IDENTITY)
		token[9] ^= 1;
	else if (mode == KM_PROOF_STALE) {
		ret = km_auth_abort(auth, false);
		if (!ret)
			ret = km_auth_begin(auth);
		if (!ret && auth->operation == previous)
			ret = -EPROTO;
	}
	if (!ret) {
		*verdict = km_auth_finish(auth, token);
		if (auth->poisoned)
			ret = -EUCLEAN;
		else if (*verdict != (mode == KM_PROOF_VALID ? 0 : -26))
			ret = -EKEYREJECTED;
		if (!auth->poisoned) {
			cleanup = km_auth_abort(auth, true);
			if (cleanup)
				ret = cleanup;
		}
	}
	explicit_bzero(token, sizeof(token));
	return ret;
}
