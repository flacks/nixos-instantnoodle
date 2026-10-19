/* Real stock-ABI wire fixtures and rejection/ownership cases for checked send. */
struct send_fixture {
	u32 app_id;
	void *req, *rsp, *table;
	size_t req_size, rsp_size;
	struct qcom_scm_qseecom_ref32 refs[QCOM_QSEECOM_MAX_REFS];
	unsigned count;
};

static struct send_fixture send_fixture(void)
{
	struct send_fixture f = {
		.app_id = 9, .req = pool, .rsp = pool, .table = pool + 128,
		.req_size = 64, .rsp_size = 64, .count = 1,
		.refs = { { .buffer = pool + 4096, .size = 64, .offset = 0 } },
	};
	reset();
	memset(pool, 0, sizeof(pool));
	memset(pool + 128, 0xa5, QCOM_QSEECOM_WHITELIST_SIZE);
	return f;
}

static int send_request(struct send_fixture *f,
			struct qcom_scm_qseecom_outcome *out)
{
	return qcom_scm_qseecom_app_send_mod32_checked(f->app_id,
		f->req, f->req_size, f->rsp, f->rsp_size, f->table,
		f->refs, f->count, out);
}

static void reject_send(struct send_fixture *f)
{
	unsigned char before[sizeof(pool)];
	struct qcom_scm_qseecom_outcome out;
	memcpy(before, pool, sizeof(pool));
	memset(&out, 0xa5, sizeof(out));
	assert(send_request(f, &out) == -EINVAL);
	assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED);
	assert(!out.app_id && !out.transport_status && !out.result && !out.data);
	assert(!out.response_type && !calls && !queries && !writes && !reads);
	assert(!qcom_scm_qseecom_quarantined);
	assert(!memcmp(before, pool, sizeof(pool)));
}

static unsigned test_send(void)
{
	struct send_fixture f;
	struct qcom_scm_qseecom_outcome out;
	unsigned cases = 0, i;
	u32 version;
	/* Stock contiguous modified-32-bit whitelist entries at offsets 0 and
	 * 32. Unused entries are zero; bit 30 (64-bit pointers) stays clear.
	 */
	static const u8 expected_table[32] = {
		0x00,0x00,0x00,0x80, 0x40,0x00,0x00,0x00,
		0x20,0x00,0x00,0x80, 0x80,0x00,0x00,0x00,
	};
	static const u8 expected_first[8] = {0x00,0x10,0x00,0x80,0,0,0,0};
	static const u8 expected_second[8] = {0x00,0x20,0x00,0x80,0,0,0,0};

#define BAD(change) do { f = send_fixture(); change; reject_send(&f); cases++; } while (0)
	BAD(f.app_id = 0);
	BAD(f.req = NULL);
	BAD(f.req_size = 0);
	BAD(f.req_size = (u64)UINT32_MAX + 1);
	BAD(f.req = (void *)(UINTPTR_MAX - 3));
	BAD(f.req = (void *)1);
	BAD(f.rsp = NULL);
	BAD(f.rsp_size = 0);
	BAD(f.rsp_size = (u64)UINT32_MAX + 1);
	BAD(f.rsp = pool + sizeof(pool) - 1);
	BAD(f.rsp = pool + 1);
	BAD(f.rsp_size = 32);
	BAD(f.table = NULL);
	BAD(f.table = pool + sizeof(pool) - 31);
	BAD(f.table = pool);
	BAD(f.table = pool + 4096);
	BAD(f.count = QCOM_QSEECOM_MAX_REFS + 1);
	BAD(f.refs[0].buffer = NULL);
	BAD(f.refs[0].size = 0);
	BAD(f.refs[0].size = (u64)UINT32_MAX + 1);
	BAD(f.refs[0].buffer = (void *)(UINTPTR_MAX - 1));
	BAD(f.refs[0].buffer = pool + sizeof(pool) - 32);
	BAD(f.refs[0].offset = 61);
	BAD(f.refs[0].offset = 0x40000000);
	BAD(f.req_size = f.rsp_size = 3);
	BAD(f.refs[0].buffer = pool + 32);
	BAD(f.rsp = pool + 4096);
	BAD(f.refs[0].buffer = pool + 144);
	BAD(f.count = 2; f.refs[1] = f.refs[0]; f.refs[1].buffer = pool + 8192);
	BAD(f.count = 2; f.refs[1] = f.refs[0]; f.refs[1].buffer = pool + 8192; f.refs[1].offset = 2);
	BAD(f.count = 2; f.refs[1] = f.refs[0]; f.refs[1].offset = 32);
	BAD(f.count = 2; f.refs[1] = f.refs[0]; f.refs[1].offset = 32; f.refs[1].buffer = pool + 4096 + 63);
	BAD(pool_phys = UINT64_MAX - 31);
	BAD(pool_phys = UINT32_MAX - 4096 - 64 + 1);
	BAD(pool_phys = (u64)UINT32_MAX + 1);
	BAD(discontinuous = true);
#undef BAD

	f = send_fixture();
	assert(send_request(&f, NULL) == -EINVAL && !calls && !queries); cases++;
	assert(qcom_scm_qseecom_app_send_mod32_checked(9, pool, 64, pool, 64,
		pool + 128, NULL, 1, &out) == -EINVAL);
	assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED && !calls && !queries); cases++;

	f = send_fixture();
	f.count = 2;
	f.refs[1] = (struct qcom_scm_qseecom_ref32){pool + 8192, 128, 32};
	assert(!send_request(&f, &out));
	assert(out.completion == QCOM_QSEECOM_COMPLETED && !out.app_id);
	assert(calls == 1 && queries == 1 && writes == 1 && reads == 1);
	assert(locks == 1 && unlocks == 1);
	assert(last.owner == 48 && last.svc == 0 && last.cmd == 6);
	/* Literal from Qualcomm's seven-value/RW argument ABI, not a test macro. */
	assert(last.arginfo == 0x8887);
	assert(last.args[0] == 9 && last.args[1] == 0x80000000 && last.args[2] == 64);
	assert(last.args[3] == 0x80000000 && last.args[4] == 64);
	assert(last.args[5] == 0x80000080 && last.args[6] == 32);
	assert(!memcmp(pool + 128, expected_table, 32));
	assert(!memcmp(pool, expected_first, 8));
	assert(!memcmp(pool + 32, expected_second, 8));
	assert(!qcom_scm_qseecom_quarantined); cases++;

	f = send_fixture(); f.rsp = pool + 256;
	assert(!send_request(&f, &out) && last.args[3] == 0x80000100); cases++;
	f = send_fixture(); f.count = 4;
	for (i = 0; i < 4; i++)
		f.refs[i] = (struct qcom_scm_qseecom_ref32){pool + 4096 * (i + 1), 64, i * 8};
	assert(!send_request(&f, &out)); cases++;
	f = send_fixture();
	assert(!qcom_scm_qseecom_app_send_mod32_checked(9, pool, 64, pool, 64,
		pool + 128, NULL, 0, &out));
	for (i = 0; i < 32; i++) assert(pool[128 + i] == 0);
	assert(pool[0] == 0); cases++;
	f = send_fixture(); pool_phys = UINT32_MAX - 4096 - 64;
	assert(!send_request(&f, &out)); cases++;

	f = send_fixture(); feature_version = 0x3fffff;
	assert(send_request(&f, &out) == -EOPNOTSUPP);
	assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED && queries == 1 && !calls);
	assert(!writes && !reads && pool[0] == 0 && pool[128] == 0xa5); cases++;
	f = send_fixture(); feature_transport = -EIO;
	assert(send_request(&f, &out) == -EIO);
	assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED && queries == 1 && !calls);
	assert(!qcom_scm_qseecom_quarantined && pool[128] == 0xa5); cases++;
	f = send_fixture(); feature_version = UINT32_MAX;
	assert(send_request(&f, &out) == -EINVAL && queries == 1 && !calls); cases++;
	f = send_fixture(); feature_version = UINT64_MAX;
	assert(send_request(&f, &out) == -EINVAL && queries == 1 && !calls); cases++;
	f = send_fixture(); qcom_scm_qseecom_quarantined = true;
	assert(send_request(&f, &out) == -EHOSTDOWN && !calls && !queries);
	assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED && pool[128] == 0xa5); cases++;

	f = send_fixture(); response.result[0] = QSEECOM_RESULT_FAILURE;
	assert(send_request(&f, &out) == -EIO);
	assert(out.completion == QCOM_QSEECOM_COMPLETED && !qcom_scm_qseecom_quarantined); cases++;
	for (i = 0; i < 4; i++) {
		f = send_fixture();
		response.result[0] = i == 3 ? UINT64_MAX : i;
		if (i == 0) transport = -EINVAL;
		assert(send_request(&f, &out) == -EUCLEAN);
		assert(out.completion == QCOM_QSEECOM_UNRESOLVED && qcom_scm_qseecom_quarantined);
		assert(calls == 1 && queries == 1 && writes == 1 && reads == 1);
		assert(send_request(&f, &out) == -EHOSTDOWN);
		assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED && queries == 1 && calls == 1);
		cases++;
	}
	reset(); version = 0xa5a5a5a5;
	assert(!qcom_scm_qseecom_whitelist_version(&version) && version == 0x400000);
	assert(queries == 1 && !calls && !writes && !reads); cases++;
	reset(); feature_transport = -EIO; version = 0xa5a5a5a5;
	assert(qcom_scm_qseecom_whitelist_version(&version) == -EIO && !version); cases++;
	reset();
	assert(qcom_scm_qseecom_whitelist_version(NULL) == -EINVAL && !queries); cases++;
	assert(!qcom_scm_qseecom_call_lock);
	return cases;
}
