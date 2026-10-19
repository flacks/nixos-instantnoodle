/* SPDX-License-Identifier: GPL-2.0-only
 * Installed OnePlus 8 G5 packets, previously exercised by the kernel probe.
 */
#ifndef ONEPLUS8_G5_PROTOCOL_H
#define ONEPLUS8_G5_PROTOCOL_H
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum {
	G5_PAGE = 4096,
	G5_OUTER = 64,
	G5_BYTES = 2 * G5_PAGE,
	G5_QUALITY_SIZE = 0x5f4a8,
	G5_QUALITY_BUFFER = 96 * G5_PAGE,
	/* Completed application rejection; transport failures remain negative. */
	G5_ENROLL_FULL = 1007,
	G5_ENROLL_DUPLICATE = 0x417,
	G5_ENROLL_AREA = 1013,
	G5_ENROLL_QUALITY = 1014,
	G5_MATCH_NONE = 1008,
	G5_MATCH_AREA = 1013,
	G5_MATCH_QUALITY = 1014,
};
struct g5_command {
	uint32_t module, id, size;
	const char *name;
};
static const struct g5_command g5_commands[] = {
    {1002, 9, 32, "wake"},	   {1002, 0, 28, "prepare"},   {1002, 1, 44, "detect"},
    {1002, 2, 272, "initialize"},  {1001, 0, 40, "algorithm"}, {1002, 3, 56, "capture-prepare"},
    {1002, 101, 80, "frame-read"},
};
static const struct g5_command g5_quality_command = {1003, 9, G5_QUALITY_SIZE, "quality"};
static const struct g5_command g5_key_command = {1000, 10, 284, "token-key"};
static const struct g5_command g5_group_command = {1000, 0, 288, "active-group"};
static const struct g5_command g5_challenge_command = {1000, 2, 40, "pre-enroll"};
static const struct g5_command g5_enroll_command = {1000, 3, 108, "authorize-enrollment"};
static const struct g5_command g5_post_enroll_command = {1000, 4, 28, "post-enroll"};
static const struct g5_command g5_sample_command = {1001, 1, 56, "enrollment-sample"};
static const struct g5_command g5_save_command = {1000, 9, 36, "save-template"};
static const struct g5_command g5_cancel_command = {1000, 8, 28, "cancel"};
static const struct g5_command g5_authenticate_command = {1000, 1, 40, "begin-authentication"};
static const struct g5_command g5_enumerate_command = {1000, 7, 112, "enumerate-templates"};
static const struct g5_command g5_authenticator_command = {1000, 5, 40, "authenticator-id"};
static const struct g5_command g5_match_command = {1001, 2, 176, "match-image"};
static const struct g5_command g5_delete_command = {1000, 6, 120, "delete-template"};
static const char g5_group_path[] = "/data/vendor/fpdata/mobile-nixos";
struct g5_result {
	uint32_t sensor_class, flags;
	unsigned completed, serial, succeeded;
	bool quality_requested, quality_valid;
	uint32_t quality_metric_1, quality_metric_2;
	bool suspected_fake;
	bool policy_valid, auth_token_required;
	uint32_t minimum_image_quality, minimum_valid_area;
	bool key_requested, key_valid;
	uint8_t key_envelope[256];
	bool enrollment_requested, token_ready, enrollment_authorized;
	uint32_t group;
	uint64_t challenge;
	uint8_t token[69];
	bool sample_requested, sample_valid;
	uint32_t finger_id, sample_part_status[2];
	uint16_t remaining;
	bool inventory_requested, inventory_valid, authenticator_valid;
	uint32_t finger_count, fingers[10];
	uint64_t authenticator_id;
	bool match_requested, authentication_started, match_valid;
	uint64_t operation_id, secure_user_id, token_timestamp;
	bool deletion_requested, deletion_acknowledged, deletion_valid;
	uint32_t delete_finger;
};
static bool g5_has_finger(const struct g5_result *result, uint32_t finger)
{
	if (result->finger_count > 10)
		return false;
	for (unsigned i = 0; i < result->finger_count; i++)
		if (result->fingers[i] == finger)
			return true;
	return false;
}
static const struct g5_command *g5_select(unsigned step, const struct g5_result *result)
{
	if (step != result->completed)
		return NULL;
	if ((unsigned)result->key_requested + result->quality_requested +
		result->enrollment_requested + result->inventory_requested +
		result->match_requested + result->deletion_requested >
	    1)
		return NULL;
	if ((result->inventory_requested || result->match_requested ||
	     result->deletion_requested) &&
	    step >= 5) {
		switch (step) {
		case 5:
			return &g5_key_command;
		case 6:
			return &g5_group_command;
		case 7:
			return &g5_authenticate_command;
		case 8:
			return &g5_enumerate_command;
		case 9:
			return &g5_authenticator_command;
		case 10:
			if (result->deletion_requested)
				return &g5_delete_command;
			return result->match_requested ? &g5_commands[5] : &g5_cancel_command;
		case 11:
			if (result->deletion_requested)
				return &g5_enumerate_command;
			return result->match_requested ? &g5_commands[6] : NULL;
		case 12:
			if (result->deletion_requested)
				return &g5_authenticator_command;
			return result->match_requested ? &g5_match_command : NULL;
		default:
			return NULL;
		}
	}
	if (result->enrollment_requested && step >= 5) {
		if (result->sample_requested && step >= 9) {
			switch (step) {
			case 9:
				return &g5_commands[5];
			case 10:
				return &g5_commands[6];
			case 11:
				return &g5_sample_command;
			case 12:
				return &g5_post_enroll_command;
			default:
				return NULL;
			}
		}
		switch (step) {
		case 5:
			return &g5_key_command;
		case 6:
			return &g5_group_command;
		case 7:
			return &g5_challenge_command;
		case 8:
			return &g5_enroll_command;
		case 9:
			return &g5_post_enroll_command;
		default:
			return NULL;
		}
	}
	if (result->key_requested && step >= 5)
		return step == 5 ? &g5_key_command : NULL;
	if (result->quality_requested && step >= 5)
		return step == 5 ? &g5_quality_command : NULL;
	if (step >= sizeof(g5_commands) / sizeof(g5_commands[0]))
		return NULL;
	return &g5_commands[step];
}
static size_t g5_buffer_size(const struct g5_result *result)
{
	return G5_PAGE + (result->quality_requested ? G5_QUALITY_BUFFER : G5_PAGE);
}
static uint32_t g5_get32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void g5_put32(uint8_t *p, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		p[i] = v >> (8 * i);
}
static void g5_put64(uint8_t *p, uint64_t v)
{
	for (unsigned i = 0; i < 8; i++)
		p[i] = v >> (8 * i);
}
static uint64_t g5_get64(const uint8_t *p)
{
	return g5_get32(p) | (uint64_t)g5_get32(p + 4) << 32;
}
static uint64_t g5_get_be64(const uint8_t *p)
{
	uint64_t value = 0;
	for (unsigned i = 0; i < 8; i++)
		value = value << 8 | p[i];
	return value;
}

/* Packet checks only: the HMAC key never leaves the trusted environment. */
static int g5_match_result(const uint8_t *p, struct g5_result *result)
{
	const uint8_t *token = p + 0x3c;
	static const uint8_t fingerprint_type[] = {0, 0, 0, 2};
	uint32_t finger = g5_get32(p + 0x30);
	uint64_t timestamp = g5_get_be64(token + 29);
	bool known = false;
	uint8_t hmac_bits = 0;

	if (!result->match_requested || !result->authentication_started ||
	    !result->inventory_valid || !result->authenticator_valid || !result->authenticator_id ||
	    !result->operation_id || !result->secure_user_id || result->finger_count > 10)
		return -EINVAL;
	for (unsigned i = 0; i < result->finger_count; i++)
		known |= result->fingers[i] == finger;
	for (unsigned i = 0; i < 32; i++)
		hmac_bits |= token[37 + i];
	if (!known || !finger || finger == UINT32_MAX || g5_get32(p + 0x2c) != result->group ||
	    p[0x91] != 1 || token[0] || g5_get64(token + 1) != result->operation_id ||
	    g5_get64(token + 9) != result->secure_user_id ||
	    g5_get64(token + 17) != result->authenticator_id ||
	    memcmp(token + 25, fingerprint_type, sizeof(fingerprint_type)) || !timestamp ||
	    timestamp == UINT64_MAX || !hmac_bits)
		return -EPROTO;
	result->finger_id = finger;
	result->token_timestamp = timestamp;
	memcpy(result->token, token, sizeof(result->token));
	result->match_valid = true;
	return 0;
}
static void g5_geometry(uint8_t *data)
{
	/* Installed HAL: touch center, sensor center, angle (float), radius. */
	g5_put32(data, 540);
	g5_put32(data + 4, 1910);
	g5_put32(data + 8, 540);
	g5_put32(data + 12, 1910);
	g5_put32(data + 16, 0x42a80000); /* 84 degrees */
	g5_put32(data + 20, 127);
}
static void g5_packet(uint8_t *data, size_t size, const struct g5_command *c, unsigned serial,
		      uint64_t milliseconds)
{
	uint8_t *payload = data + G5_PAGE;
	memset(data, 0, size);
	g5_put32(data + 8, c->size);
	g5_put32(data + 12, serial + 1);
	g5_put64(data + 16, milliseconds);
	g5_put32(data + 28, UINT32_MAX);
	g5_put32(payload + 4, c->module);
	g5_put32(payload + 8, c->id);
	g5_put32(payload + 12, UINT32_MAX);
}
static int g5_status(const uint8_t *data, const struct g5_command *c)
{
	const uint8_t *p = data + G5_PAGE;
	uint32_t outer = g5_get32(data + 28), status = g5_get32(p + 12);
	if (outer == UINT32_MAX || status == UINT32_MAX || g5_get32(p + 4) != c->module ||
	    g5_get32(p + 8) != c->id)
		return -EPROTO;
	if (c == &g5_enroll_command && status == outer && status == G5_ENROLL_FULL)
		return status;
	if (c == &g5_sample_command && status == outer &&
	    (status == G5_ENROLL_DUPLICATE || status == G5_ENROLL_AREA ||
	     status == G5_ENROLL_QUALITY))
		return status;
	if (c == &g5_match_command && status == outer &&
	    (status == G5_MATCH_NONE || status == G5_MATCH_AREA || status == G5_MATCH_QUALITY))
		return status;
	return outer || status ? -EREMOTEIO : 0;
}
static int g5_prepare(uint8_t *data, size_t size, unsigned step, uint64_t milliseconds,
		      const struct g5_result *result)
{
	const struct g5_command *c = g5_select(step, result);
	if (!c)
		return -EINVAL;
	if (size < g5_buffer_size(result))
		return -EMSGSIZE;
	if (step >= 3 && result->sensor_class != 0)
		return -EOPNOTSUPP;
	if (step >= 5 && result->flags != 1)
		return -ENODATA;
	if ((result->enrollment_requested || result->inventory_requested ||
	     result->match_requested || result->deletion_requested) &&
	    (result->group < 2000000 || result->group >= 3000000 ||
	     (step >= 6 && !result->key_valid)))
		return -EINVAL;
	if (result->deletion_requested &&
	    (!result->delete_finger || result->delete_finger == UINT32_MAX ||
	     (step >= 10 && (!result->authentication_started || !result->inventory_valid ||
			     !result->authenticator_valid)) ||
	     (step == 10 && !g5_has_finger(result, result->delete_finger))))
		return -EINVAL;
	if (result->match_requested &&
	    (!result->operation_id || !result->secure_user_id ||
	     (step >= 10 && (!result->authentication_started || !result->inventory_valid ||
			     !result->authenticator_valid || !result->finger_count ||
			     !result->authenticator_id))))
		return -ENODATA;
	if (result->enrollment_requested &&
	    ((step >= 9 && !result->enrollment_authorized) ||
	     (step == 8 && (!result->challenge || !result->token_ready))))
		return -EINVAL;
	if (c == &g5_key_command &&
	    (g5_get32(result->key_envelope) || g5_get32(result->key_envelope + 4) != 12 ||
	     !g5_get32(result->key_envelope + 8) || g5_get32(result->key_envelope + 8) > 244))
		return -EINVAL;
	uint8_t *payload = data + G5_PAGE;
	g5_packet(data, size, c, result->serial, milliseconds);
	if (c == &g5_key_command) {
		memcpy(payload + 28, result->key_envelope, sizeof(result->key_envelope));
	} else if (c == &g5_group_command) {
		g5_put32(payload + 28, result->group);
		memcpy(payload + 32, g5_group_path, sizeof(g5_group_path));
	} else if (c == &g5_enroll_command) {
		g5_put32(payload + 28, result->group);
		memcpy(payload + 33, result->token, sizeof(result->token));
	} else if (c == &g5_challenge_command || c == &g5_post_enroll_command) {
		/* These commands have no input beyond the common header. */
	} else if (c == &g5_authenticate_command) {
		g5_put32(payload + 28, result->group);
		/* Inventory uses zero; matching binds the reply to a fresh random operation. */
		g5_put64(payload + 32, result->operation_id);
	} else if (c == &g5_enumerate_command) {
		for (unsigned offset = 28; offset < c->size; offset += 4)
			g5_put32(payload + offset, UINT32_MAX);
	} else if (c == &g5_authenticator_command) {
		g5_put64(payload + 32, UINT64_MAX);
	} else if (c == &g5_delete_command) {
		g5_put32(payload + 28, result->group);
		g5_put32(payload + 32, result->delete_finger);
		for (unsigned offset = 36; offset < c->size; offset += 4)
			g5_put32(payload + offset, UINT32_MAX);
	} else if (c == &g5_match_command) {
		/* First stage, normal authentication, one physical sensor. */
		g5_put32(payload + 0x2c, UINT32_MAX);
		g5_put32(payload + 0x30, UINT32_MAX);
		payload[0x3c + 28] = 2; /* Packed HAT: big-endian fingerprint type. */
		g5_put64(payload + 0x88, 1);
		payload[0x90] = 1;
		/* The transport adds monotonic microseconds at 0xa8 before submission. */
	} else if (c == &g5_sample_command) {
		/* Output-only fields: an unwritten reply must not look like completion. */
		g5_put32(payload + 28, UINT32_MAX);
		g5_put32(payload + 32, UINT32_MAX);
		payload[40] = payload[41] = 0xff;
		g5_put32(payload + 44, UINT32_MAX);
		g5_put32(payload + 48, UINT32_MAX);
	} else if (c == &g5_quality_command) {
		/* Single sensor, default factory test variant; no persistent enrollment. */
		g5_put32(payload + 36, UINT32_MAX);
		g5_put32(payload + 40, UINT32_MAX);
		g5_geometry(payload + 0x5f490);
	} else if (step == 3) {
		/* Stock direct-chip initialization: skip normal store commit. */
		g5_put32(payload + 268, 1);
	} else if (c == &g5_commands[5]) {
		g5_put32(payload + 28, result->match_requested ? 0 : 1);
		g5_put32(payload + 32, result->match_requested ? 2 : 1);
		g5_put64(payload + 40, 1);
	} else if (c == &g5_commands[6]) {
		g5_put64(payload + 32, 1);
		g5_geometry(payload + 44);
	}
	return 0;
}
static int g5_validate(const uint8_t *data, size_t size, unsigned step, struct g5_result *result)
{
	const struct g5_command *c = g5_select(step, result);
	if (!c)
		return -EINVAL;
	if (size < g5_buffer_size(result))
		return -EMSGSIZE;
	const uint8_t *p = data + G5_PAGE;
	int status = g5_status(data, c);
	if (status)
		return status;
	if (c == &g5_key_command) {
		result->key_valid = true;
	} else if (c == &g5_challenge_command) {
		result->challenge = g5_get32(p + 32) | (uint64_t)g5_get32(p + 36) << 32;
		if (!result->challenge)
			return -EPROTO;
	} else if (c == &g5_enroll_command) {
		result->enrollment_authorized = true;
	} else if (c == &g5_authenticate_command) {
		result->authentication_started = true;
	} else if (c == &g5_match_command) {
		int ret = g5_match_result(p, result);
		if (ret)
			return ret;
	} else if (c == &g5_delete_command) {
		if (g5_get32(p + 36) != 1 || g5_get32(p + 40) != result->delete_finger ||
		    g5_get32(p + 80) != result->group)
			return -EPROTO;
		result->deletion_acknowledged = true;
	} else if (c == &g5_group_command || c == &g5_post_enroll_command ||
		   c == &g5_cancel_command) {
		/* Status is the complete reply. */
	} else if (c == &g5_enumerate_command) {
		uint32_t count = g5_get32(p + 28);
		if (count > 10)
			return -EPROTO;
		for (unsigned i = 0; i < count; i++) {
			uint32_t finger = g5_get32(p + 72 + i * 4);
			if (g5_get32(p + 32 + i * 4) != result->group || !finger ||
			    finger == UINT32_MAX)
				return -EPROTO;
			for (unsigned j = 0; j < i; j++)
				if (finger == g5_get32(p + 72 + j * 4))
					return -EPROTO;
		}
		if (result->deletion_requested && step == 11) {
			if (!result->deletion_acknowledged || !result->finger_count ||
			    count != result->finger_count - 1)
				return -EPROTO;
			for (unsigned i = 0; i < count; i++) {
				uint32_t finger = g5_get32(p + 72 + i * 4);
				if (finger == result->delete_finger ||
				    !g5_has_finger(result, finger))
					return -EPROTO;
			}
			result->deletion_valid = true;
		}
		for (unsigned i = 0; i < count; i++)
			result->fingers[i] = g5_get32(p + 72 + i * 4);
		result->finger_count = count;
		result->inventory_valid = true;
	} else if (c == &g5_authenticator_command) {
		uint64_t id = g5_get32(p + 32) | (uint64_t)g5_get32(p + 36) << 32;
		if (!result->inventory_valid || id == UINT64_MAX || (result->finger_count && !id))
			return -EPROTO;
		result->authenticator_id = id;
		result->authenticator_valid = true;
	} else if (c == &g5_sample_command) {
		uint32_t group = g5_get32(p + 28), finger = g5_get32(p + 32);
		uint16_t remaining = p[40] | (uint16_t)p[41] << 8;
		if (group != result->group || finger == UINT32_MAX || remaining > INT16_MAX)
			return -ENODATA;
		result->finger_id = finger;
		result->remaining = remaining;
		result->sample_part_status[0] = g5_get32(p + 44);
		result->sample_part_status[1] = g5_get32(p + 48);
		result->sample_valid = true;
	} else if (c == &g5_quality_command) {
		uint32_t first = g5_get32(p + 36), second = g5_get32(p + 40);
		if (first > INT32_MAX || second > INT32_MAX || p[44] > 1)
			return -EPROTO;
		result->quality_metric_1 = first;
		result->quality_metric_2 = second;
		result->suspected_fake = p[44];
		result->quality_valid = true;
	} else if (step == 2) {
		if (g5_get32(p + 28) != 3 || g5_get32(p + 32) > 1 || g5_get32(p + 36) != 182 ||
		    g5_get32(p + 40) != 132)
			return -EPROTO;
		result->sensor_class = g5_get32(p + 32);
	} else if (step == 3) {
		if (g5_get32(p + 184) != 2 || g5_get32(p + 192) != 1 || g5_get32(p + 264) != 64 ||
		    g5_get32(p + 268) != 1 || p[28 + 0x77] || p[28 + 0x1c] > 1)
			return -EPROTO;
		/* The installed init callback returns the 156-byte live configuration. */
		result->auth_token_required = p[28 + 0x1c];
		result->minimum_image_quality = g5_get32(p + 28 + 0x0c);
		result->minimum_valid_area = g5_get32(p + 28 + 0x10);
		result->policy_valid = true;
	} else if (step == 4) {
		if ((g5_get32(p + 28) & ~1U) || g5_get32(p + 32) != 120 || g5_get32(p + 36) != 180)
			return -EPROTO;
		result->flags = g5_get32(p + 28);
	}
	result->completed++;
	return 0;
}
#endif
