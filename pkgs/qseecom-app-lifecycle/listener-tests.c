/* Fault injection runs the actual checked registration and exchange code. */
static unsigned serviced;
static int provider_result;
static unsigned long provider_delay;
static u32 serviced_ids[300];

static int service(struct qcom_scm_qseecom_listener *listener)
{
	assert(qcom_scm_qseecom_call_lock && reads == writes);
	assert(!listener->owner || listener->owner->refs);
	assert(serviced < 300);
	serviced_ids[serviced++] = listener->id;
	jiffies += provider_delay;
	memset(listener->buffer, 0x53, listener->size);
	return provider_result;
}

static struct qcom_scm_qseecom_listener listener_fixture(struct module *owner)
{
	reset();
	*owner = (struct module){};
	serviced = 0;
	provider_result = 0;
	provider_delay = 0;
	return (struct qcom_scm_qseecom_listener) {
		.id = 10, .buffer = pool + 2 * PAGE_SIZE, .size = PAGE_SIZE,
		.service = service, .owner = owner,
	};
}

static void scripted(u64 result, u64 type, u64 data, int status)
{
	assert(script_count < 300);
	script[script_count].response = (struct qcom_scm_res){{result, type, data}};
	script[script_count++].transport = status;
}

static void register_listener(struct qcom_scm_qseecom_listener *listener)
{
	struct qcom_scm_qseecom_outcome out;
	assert(!qcom_scm_qseecom_listener_register_checked(listener, &out));
	assert(out.completion == QCOM_QSEECOM_COMPLETED && !out.app_id);
	assert(!out.transport_status && !out.listener_status);
	assert(last.owner == 50 && last.svc == 2 && last.cmd == 1);
	/* Stock register ABI: listener id, RW buffer address, length. */
	assert(last.arginfo == 0x83 && last.args[0] == listener->id);
	assert(last.args[1] == qcom_tzmem_to_phys(listener->buffer));
	assert(last.args[2] == listener->size);
	assert(!qcom_scm_qseecom_quarantined);
}

static unsigned test_listeners(void)
{
	struct module owner;
	struct qcom_scm_qseecom_listener a, b, many[16];
	struct qcom_scm_qseecom_outcome out;
	unsigned cases = 0, before;
	struct send_fixture command;

#define BAD(change) do { \
	a = listener_fixture(&owner); change; \
	memset(&out, 0xa5, sizeof(out)); \
	assert(qcom_scm_qseecom_listener_register_checked(&a, &out) == -EINVAL); \
	assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED && !calls && !owner.refs); \
	assert(!out.listener_status && !qcom_scm_qseecom_quarantined); cases++; \
} while (0)
	BAD(a.id = 0);
	BAD(a.buffer = NULL);
	BAD(a.size = 0);
	BAD(a.size = (u64)U32_MAX + 1);
	BAD(a.service = NULL);
	BAD(a.buffer = pool + 1);
	BAD(a.buffer = pool + sizeof(pool));
	BAD(a.size = sizeof(pool));
	BAD(pool_phys = UINT64_MAX - PAGE_SIZE);
	BAD(discontinuous = true);
#undef BAD
	a = listener_fixture(&owner);
	assert(qcom_scm_qseecom_listener_register_checked(NULL, &out) == -EINVAL);
	assert(qcom_scm_qseecom_listener_register_checked(&a, NULL) == -EINVAL);
	assert(qcom_scm_qseecom_listener_unregister_checked(NULL, &out) == -EINVAL);
	assert(qcom_scm_qseecom_listener_unregister_checked(&a, NULL) == -EINVAL);
	assert(qcom_scm_qseecom_listener_unregister_checked(&a, &out) == -ENOENT);
	assert(!calls && !owner.refs); cases += 5;

	a = listener_fixture(&owner); owner.dying = true;
	assert(qcom_scm_qseecom_listener_register_checked(&a, &out) == -ENODEV);
	assert(!calls && !owner.refs); cases++;
	a = listener_fixture(&owner); register_listener(&a);
	assert(owner.refs == 1); before = calls;
	assert(qcom_scm_qseecom_listener_register_checked(&a, &out) == -EEXIST);
	b = a; b.buffer = pool + 3 * PAGE_SIZE;
	assert(qcom_scm_qseecom_listener_register_checked(&b, &out) == -EEXIST);
	b.id = 0x7000; b.buffer = a.buffer;
	assert(qcom_scm_qseecom_listener_register_checked(&b, &out) == -EINVAL);
	b = a;
	assert(qcom_scm_qseecom_listener_unregister_checked(&b, &out) == -ENOENT);
	assert(calls == before && owner.refs == 1); cases += 4;
	assert(!qcom_scm_qseecom_listener_unregister_checked(&a, &out));
	assert(last.owner == 50 && last.svc == 2 && last.cmd == 2);
	assert(last.arginfo == 1 && last.args[0] == 10);
	assert(!owner.refs && !qcom_scm_qseecom_quarantined); cases++;

	a = listener_fixture(&owner);
	for (unsigned i = 0; i < 16; i++) {
		many[i] = a; many[i].id = 100 + i;
		many[i].buffer = pool + i * PAGE_SIZE;
		register_listener(&many[i]);
	}
	a.buffer = pool + 17 * PAGE_SIZE; before = calls;
	assert(qcom_scm_qseecom_listener_register_checked(&a, &out) == -ENOSPC);
	assert(calls == before && owner.refs == 16);
	for (unsigned i = 0; i < 16; i++)
		assert(!qcom_scm_qseecom_listener_unregister_checked(&many[i], &out));
	assert(!owner.refs); cases++;

	/* Terminal registration rejection releases the callback module. */
	a = listener_fixture(&owner); response.result[0] = QSEECOM_RESULT_FAILURE;
	assert(qcom_scm_qseecom_listener_register_checked(&a, &out) == -EIO);
	assert(out.completion == QCOM_QSEECOM_COMPLETED && !owner.refs);
	assert(!qcom_scm_qseecom_quarantined); cases++;

	/* Every ambiguous registration outcome retains the callback and buffer. */
	for (unsigned i = 0; i < 4; i++) {
		a = listener_fixture(&owner);
		if (i == 0) transport = -EIO;
		else response.result[0] = i == 3 ? 42 : i;
		assert(qcom_scm_qseecom_listener_register_checked(&a, &out) == -EUCLEAN);
		assert(out.completion == QCOM_QSEECOM_UNRESOLVED && owner.refs == 1);
		assert(qseecom_listeners[0] == &a && qcom_scm_qseecom_quarantined);
		before = calls;
		assert(qcom_scm_qseecom_listener_unregister_checked(&a, &out) == -EHOSTDOWN);
		assert(calls == before && owner.refs == 1 && !serviced); cases++;
	}
	for (unsigned i = 0; i < 3; i++) {
		a = listener_fixture(&owner); register_listener(&a);
		if (i == 0) response.result[0] = QSEECOM_RESULT_FAILURE;
		if (i == 1) transport = -EIO;
		if (i == 2) response.result[0] = QSEECOM_RESULT_INCOMPLETE;
		assert(qcom_scm_qseecom_listener_unregister_checked(&a, &out) == (i ? -EUCLEAN : -EIO));
		assert(owner.refs == 1 && qseecom_listeners[0] == &a);
		assert(out.completion == (i ? QCOM_QSEECOM_UNRESOLVED : QCOM_QSEECOM_COMPLETED)); cases++;
	}

	/* A load can request both services, repeatedly, before returning its id. */
	a = listener_fixture(&owner); register_listener(&a);
	b = a; b.id = 0x7000; b.buffer = pool + 3 * PAGE_SIZE; register_listener(&b);
	scripted(1, 0xee02, 10, 0); scripted(1, 0xee02, 0x7000, 0);
	scripted(1, 0xee02, 10, 0); scripted(0, 0xee01, 9, 0);
	assert(!qcom_scm_qseecom_app_load_checked(pool, 512, PAGE_SIZE, &out));
	assert(out.completion == QCOM_QSEECOM_COMPLETED && out.app_id == 9);
	assert(serviced == 3 && script_index == 4 && owner.refs == 2);
	for (unsigned i = 1; i < 4; i++) {
		assert(history[i].owner == 50 && history[i].svc == 2 && history[i].cmd == 3);
		assert(history[i].arginfo == 2 && history[i].args[0] == serviced_ids[i - 1]);
		assert(!history[i].args[1]);
	}
	assert(!qcom_scm_qseecom_quarantined && writes == reads); cases++;

	/* The fingerprint modified-command path uses the same callback loop. */
	command = send_fixture(); a = listener_fixture(&owner); register_listener(&a);
	scripted(1, 0xee02, 10, 0); scripted(0, 0, 0, 0);
	assert(!send_request(&command, &out));
	assert(out.completion == QCOM_QSEECOM_COMPLETED && !out.listener_status);
	assert(serviced == 1 && script_index == 2 && queries == 1);
	assert(history[0].owner == 48 && history[0].cmd == 6); cases++;

	/* Failed providers are answered as failure, never a fake success. */
	for (unsigned i = 0; i < 3; i++) {
		a = listener_fixture(&owner); register_listener(&a);
		provider_result = i == 0 ? -EIO : i == 1 ? -ETIMEDOUT : 1;
		scripted(1, 0xee02, 10, 0); scripted(QSEECOM_RESULT_FAILURE, 0, 0, 0);
		assert(qcom_scm_qseecom_app_shutdown_checked(9, &out) == -EIO);
		assert(out.completion == QCOM_QSEECOM_COMPLETED && history[1].args[1] == 1);
		assert(!qcom_scm_qseecom_quarantined && owner.refs == 1); cases++;
	}

	/* Refuse malformed/unknown callbacks without sending an acknowledgement. */
	for (unsigned i = 0; i < 4; i++) {
		a = listener_fixture(&owner); register_listener(&a);
		scripted(1, i == 0 ? 0 : 0xee02,
			 i == 1 ? 0 : i == 2 ? (u64)U32_MAX + 1 : 11, 0);
		assert(qcom_scm_qseecom_app_shutdown_checked(9, &out) == -EUCLEAN);
		assert(out.completion == QCOM_QSEECOM_UNRESOLVED && !out.transport_status);
		assert(out.listener_status == (i == 3 ? -ENOENT : -EPROTO));
		assert(script_index == 1 && !serviced && owner.refs == 1);
		assert(qcom_scm_qseecom_quarantined); cases++;
	}
	for (unsigned i = 0; i < 3; i++) {
		a = listener_fixture(&owner); register_listener(&a);
		scripted(1, 0xee02, 10, 0);
		scripted(i == 1 ? QSEECOM_RESULT_BLOCKED_ON_LISTENER : 42, 0xee02, 10, i == 0 ? -EIO : 0);
		assert(qcom_scm_qseecom_app_shutdown_checked(9, &out) == -EUCLEAN);
		assert(out.completion == QCOM_QSEECOM_UNRESOLVED && owner.refs == 1);
		assert(qcom_scm_qseecom_quarantined && serviced == 1); cases++;
	}

	/* Both count and time bounds preserve the outstanding request's memory. */
	for (unsigned i = 0; i < 2; i++) {
		a = listener_fixture(&owner); register_listener(&a);
		provider_delay = i ? 10000 : 0;
		for (unsigned n = 0; n < 258; n++) scripted(1, 0xee02, 10, 0);
		assert(qcom_scm_qseecom_app_shutdown_checked(9, &out) == -EUCLEAN);
		assert(out.completion == QCOM_QSEECOM_UNRESOLVED && out.listener_status == -ETIMEDOUT);
		assert(serviced == (i ? 3 : 256) && script_index == serviced + 1);
		assert(owner.refs == 1 && qcom_scm_qseecom_quarantined); cases++;
	}
	/* Time accounting remains correct across jiffies wraparound. */
	a = listener_fixture(&owner); register_listener(&a);
	jiffies = ULONG_MAX - 9999; provider_delay = 10000;
	for (unsigned n = 0; n < 5; n++) scripted(1, 0xee02, 10, 0);
	assert(qcom_scm_qseecom_app_shutdown_checked(9, &out) == -EUCLEAN);
	assert(out.listener_status == -ETIMEDOUT && serviced == 3 && owner.refs == 1); cases++;
	reset();
	return cases;
}
