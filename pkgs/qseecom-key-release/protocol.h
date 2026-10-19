/* SPDX-License-Identifier: GPL-2.0-only */
/* Exact legacy Keymaster 4.558 ABI already exercised by qseecom-utc-probe.
 * Unwrap only: no key generation, listeners, version queries, key deletion,
 * root-of-trust setters, upgrades or secure-storage provisioning commands.
 */
#define QKM_BUFFER_SIZE 0xa000
#define QKM_HEADER_SIZE 108
#define QKM_MAX_BLOB 1024
#define QKM_MAX_ENVELOPE (QKM_HEADER_SIZE + QKM_MAX_BLOB)

struct qkm_request {
	u8 *buffer;
	u64 operation;
	bool poisoned;
	int (*send)(struct qkm_request *p, u32 size);
};

static bool qkm_window(u32 capacity, u32 offset, u32 size)
{
	return offset >= 16 && offset <= capacity && size == 32 &&
	       size <= capacity - offset;
}

static bool qkm_envelope_valid(const u8 *data, u32 size)
{
	u32 blob_size;

	if (size < QKM_HEADER_SIZE || size > QKM_MAX_ENVELOPE ||
	    memcmp(data, "KMGCMT01", 8) || get_unaligned_le32(data + 8) != 1)
		return false;
	blob_size = get_unaligned_le32(data + 12);
	return blob_size >= 0x18b && blob_size <= QKM_MAX_BLOB &&
	       size - QKM_HEADER_SIZE == blob_size &&
	       get_unaligned_le64(data + QKM_HEADER_SIZE) == 0x4b4d4b44;
}

static int qkm_call(struct qkm_request *p, u32 size, s32 *status)
{
	int ret;

	memset(p->buffer + size, 0xff, 16);
	if (get_unaligned_le32(p->buffer) == 0x112) {
		put_unaligned_le32(16, p->buffer + size + 8);
		put_unaligned_le32(QKM_BUFFER_SIZE - size - 16, p->buffer + size + 12);
	}
	ret = p->send(p, size);
	if (ret) {
		/* The exported SCM API cannot distinguish pending DMA ownership
		 * from other transport failures. Never reuse/free this allocation.
		 */
		p->poisoned = true;
		return ret;
	}
	*status = (s32)get_unaligned_le32(p->buffer + size);
	return 0;
}

static int qkm_characteristics(struct qkm_request *p, const u8 *blob,
			       u32 length, s32 *status)
{
	memset(p->buffer, 0, QKM_BUFFER_SIZE);
	put_unaligned_le32(0x109, p->buffer);
	put_unaligned_le32(28, p->buffer + 4);
	put_unaligned_le32(length, p->buffer + 8);
	memcpy(p->buffer + 28, blob, length);
	return qkm_call(p, 28 + length, status);
}

static int qkm_configure(struct qkm_request *p)
{
	static const u32 tags[] = { 0x300002c1, 0x300002c2, 0x300002ce };
	s32 status;
	unsigned int i;
	int ret;

	memset(p->buffer, 0, QKM_BUFFER_SIZE);
	put_unaligned_le32(0x116, p->buffer);
	put_unaligned_le32(12, p->buffer + 4);
	put_unaligned_le32(ARRAY_SIZE(tags), p->buffer + 8);
	for (i = 0; i < ARRAY_SIZE(tags); i++)
		put_unaligned_le32(tags[i], p->buffer + 12 + i * 12);
	ret = qkm_call(p, 48, &status);
	return ret ? ret : status ? -EPROTO : 0;
}

static bool qkm_policy_valid(const u8 *b)
{
	/* Check only after the TA authenticates the opaque blob. */
	return b[0x34] && get_unaligned_le32(b + 0x35) == 32 &&
	       b[0x39] && get_unaligned_le32(b + 0x3a) == 256 &&
	       get_unaligned_le32(b + 0x30) == 2 &&
	       get_unaligned_le32(b + 0x1c) == 0 && get_unaligned_le32(b + 0x20) == 1 &&
	       get_unaligned_le32(b + 0x52) == 1 && get_unaligned_le32(b + 0x3e) == 32 &&
	       b[0x9f] && get_unaligned_le32(b + 0xa0) == 128 && b[0xef];
}

static int qkm_begin(struct qkm_request *p, const u8 *envelope)
{
	u32 blob_size = get_unaligned_le32(envelope + 12);
	u32 params = 24 + blob_size, size = params + 60;
	static const u32 tags[][2] = {
		{ 0x20000004, 32 }, { 0x20000006, 1 }, { 0x300003eb, 128 },
	};
	s32 status;
	unsigned int i;
	int ret;

	memset(p->buffer, 0, QKM_BUFFER_SIZE);
	put_unaligned_le32(0x10f, p->buffer);
	put_unaligned_le32(1, p->buffer + 4);
	put_unaligned_le32(24, p->buffer + 8);
	put_unaligned_le32(blob_size, p->buffer + 12);
	put_unaligned_le32(params, p->buffer + 16);
	put_unaligned_le32(4, p->buffer + 20);
	memcpy(p->buffer + 24, envelope + QKM_HEADER_SIZE, blob_size);
	for (i = 0; i < ARRAY_SIZE(tags); i++) {
		put_unaligned_le32(tags[i][0], p->buffer + params + i * 12);
		put_unaligned_le32(tags[i][1], p->buffer + params + i * 12 + 4);
	}
	put_unaligned_le32(0x900003e9, p->buffer + params + 36);
	put_unaligned_le32(48, p->buffer + params + 40);
	put_unaligned_le32(12, p->buffer + params + 44);
	memcpy(p->buffer + params + 48, envelope + 16, 12);
	ret = qkm_call(p, size, &status);
	if (ret || status)
		return ret ? ret : -EKEYREJECTED;
	p->operation = get_unaligned_le64(p->buffer + size + 8);
	if (!p->operation || p->operation == U64_MAX) {
		p->poisoned = true;
		return -EUCLEAN;
	}
	return 0;
}

static int qkm_abort(struct qkm_request *p, bool finished)
{
	s32 status;
	int ret;

	memset(p->buffer, 0, QKM_BUFFER_SIZE);
	put_unaligned_le32(0x113, p->buffer);
	put_unaligned_le64(p->operation, p->buffer + 4);
	ret = qkm_call(p, 12, &status);
	if (ret || (status != 0 && status != -28)) {
		p->poisoned = true;
		return -EUCLEAN;
	}
	p->operation = 0;
	return finished && status != -28 ? -EPROTO : 0;
}

static int qkm_unwrap(struct qkm_request *p, const u8 *envelope, u32 size, u8 output[32])
{
	u8 plaintext[32] = {}, digest[32] = {};
	u8 *response;
	u32 length;
	s32 status;
	int ret, closed;

	memzero_explicit(output, 32);
	if (p->poisoned || p->operation)
		return -EUCLEAN;
	if (!qkm_envelope_valid(envelope, size))
		return -EINVAL;
	length = get_unaligned_le32(envelope + 12);
	ret = qkm_characteristics(p, envelope + QKM_HEADER_SIZE, length, &status);
	if (ret)
		goto out;
	if (status == -64) {
		ret = qkm_configure(p);
		if (ret)
			goto out;
		ret = qkm_characteristics(p, envelope + QKM_HEADER_SIZE, length, &status);
		if (ret)
			goto out;
	}
	if (status || !qkm_policy_valid(envelope + QKM_HEADER_SIZE)) {
		ret = -EKEYREJECTED;
		goto out;
	}
	ret = qkm_begin(p, envelope);
	if (ret)
		goto out;
	memset(p->buffer, 0, QKM_BUFFER_SIZE);
	put_unaligned_le32(0x112, p->buffer);
	put_unaligned_le64(p->operation, p->buffer + 4);
	put_unaligned_le32(36, p->buffer + 20);
	put_unaligned_le32(48, p->buffer + 24);
	memcpy(p->buffer + 36, envelope + 28, 48);
	ret = qkm_call(p, 84, &status);
	if (ret)
		goto out;
	response = p->buffer + 84;
	if (status) {
		ret = -EKEYREJECTED;
	} else if (!qkm_window(QKM_BUFFER_SIZE - 84,
			      get_unaligned_le32(response + 8),
			      get_unaligned_le32(response + 12))) {
		ret = -EPROTO;
	} else {
		memcpy(plaintext, response + get_unaligned_le32(response + 8), 32);
	}
	closed = qkm_abort(p, true);
	if (closed)
		ret = closed;
	if (ret)
		goto out;
	sha256(plaintext, 32, digest);
	if (memcmp(digest, envelope + 76, 32)) {
		ret = -EBADMSG;
		goto out;
	}
	memcpy(output, plaintext, 32);
out:
	if (p->operation && !p->poisoned) {
		closed = qkm_abort(p, false);
		if (closed)
			ret = closed;
	}
	memzero_explicit(plaintext, sizeof(plaintext));
	memzero_explicit(digest, sizeof(digest));
	if (ret)
		memzero_explicit(output, 32);
	return ret;
}
