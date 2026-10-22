/* SPDX-License-Identifier: GPL-2.0 */
/* Run the real callback/sender with a deterministic APR firmware peer. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

typedef uint32_t u32;
typedef uint16_t u16;
typedef unsigned int wait_queue_head_t;
typedef unsigned int spinlock_t;
struct mutex { bool held; };
struct completion { unsigned int done; };
struct list_head { int unused; };
struct q6core_svc_api_info { int unused; };
struct device { void *data; struct device *parent; };
struct apr_device { struct device dev; };
struct apr_hdr {
    u16 hdr_field, pkt_size;
    u16 src_port, dest_port;
    u32 token, opcode;
};
struct apr_pkt { struct apr_hdr hdr; };
struct apr_resp_pkt { struct apr_hdr hdr; void *payload; size_t payload_size; };
struct aprv2_ibasic_rsp_result_t { u32 opcode, status; };
struct q6afe_port { struct aprv2_ibasic_rsp_result_t result; wait_queue_head_t wait; int refcount; };
#define __packed __attribute__((packed))
#define GFP_KERNEL 0
#define APR_BASIC_RSP_RESULT 0x000110e8
#define APR_HDR_SIZE sizeof(struct apr_hdr)
#define APR_HDR_FIELD(a, b, c) 0
#define APR_HDR_LEN(a) 0
#define APR_MSG_TYPE_SEQ_CMD 0
#define APR_PKT_VER 0
#define EXPORT_SYMBOL(a)
#define BIT(n) (1U << (n))
#define fallthrough __attribute__((fallthrough))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define dev_err(...) ((void)0)
#define msecs_to_jiffies(x) (x)
#define lockdep_assert_held(x) assert((x)->held)
#define wait_event_timeout(w, condition, timeout) ((void)(w), (void)(timeout), (condition) ? 1 : 0)
#define spin_lock_irqsave(lock, flags) do { assert(!*(lock)); *(lock) = 1; (flags) = 0; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { assert(*(lock)); *(lock) = 0; (void)(flags); } while (0)
static void mutex_lock(struct mutex *m) { assert(!m->held); m->held = true; }
static void (*unlock_hook)(void);
static void mutex_unlock(struct mutex *m)
{
    assert(m->held);
    m->held = false;
    if (unlock_hook)
        unlock_hook();
}
static void wake_up(wait_queue_head_t *w) { ++*w; }
static void reinit_completion(struct completion *c) { c->done = 0; }
static void complete(struct completion *c) { ++c->done; }
static int wait_for_completion_timeout(struct completion *c, int timeout) { return c->done != 0; }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static void *kzalloc(size_t n, int flags) { return calloc(1, n); }
static void kfree(void *p) { free(p); }
static void cleanup_free(void *p) { free(*(void **)p); }
#define __free(x) __attribute__((cleanup(cleanup_free)))
static size_t strscpy(char *d, const char *s, size_t n) { snprintf(d, n, "%s", s); return strlen(d); }
static void q6afe_port_free(int *p) { (void)p; }
static void kref_put(int *p, void (*f)(int *)) { (void)p; (void)f; }

/* DRIVER DECLARATIONS */
static struct q6afe_port *q6afe_find_port(struct q6afe *afe, int token) { return NULL; }
static int q6afe_callback(struct apr_device *, const struct apr_resp_pkt *);
static int apr_send_pkt(struct apr_device *, struct apr_pkt *);
/* DRIVER FUNCTIONS */

static const char *scenario;
static u32 old_token, active_token, sent_handle, sent_block;
static int sends, delivered;
static const u32 handle_value = 0x83ab1123;

static void reply(struct apr_device *adev, u32 opcode, u32 token, u32 a, u32 b, size_t size)
{
    u32 words[2] = {a, b};
    size_t page = sysconf(_SC_PAGESIZE);
    char *mapping = mmap(NULL, page * 2, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(mapping != MAP_FAILED && size <= sizeof(words));
    assert(mprotect(mapping + page, page, PROT_NONE) == 0);
    void *payload = mapping + page - size;
    memcpy(payload, words, size);
    struct apr_resp_pkt reply = {.hdr = {.opcode = opcode, .token = token},
                                 .payload = payload, .payload_size = size};
    q6afe_callback(adev, &reply);
    assert(munmap(mapping, page * 2) == 0);
    ++delivered;
}

static int apr_send_pkt(struct apr_device *adev, struct apr_pkt *pkt)
{
    ++sends;
    active_token = pkt->hdr.token;
    if (!strcmp(scenario, "send-error"))
        return -EPIPE;
    if (!strcmp(scenario, "timeout")) {
        old_token = active_token;
        return 1;
    }
    if (pkt->hdr.opcode == AFE_CMD_REMOTE_LPASS_CORE_HW_DEVOTE_REQUEST) {
        struct afe_cmd_remote_lpass_core_hw_devote_request *p = (void *)pkt + APR_HDR_SIZE;
        sent_handle = p->client_handle;
        sent_block = p->hw_block_id;
        if (!strcmp(scenario, "release-timeout"))
            return 1;
        reply(adev, APR_BASIC_RSP_RESULT, active_token, pkt->hdr.opcode,
              !strcmp(scenario, "release-error") ? 1 : 0, 8);
        return 1;
    }
    if (!strcmp(scenario, "reject")) {
        reply(adev, APR_BASIC_RSP_RESULT, active_token, pkt->hdr.opcode, 0x16, 8);
    } else if (!strcmp(scenario, "wrong-token")) {
        reply(adev, AFE_CMD_RSP_REMOTE_LPASS_CORE_HW_VOTE_REQUEST, active_token + 1,
              handle_value, 0, 4);
    } else if (!strcmp(scenario, "wrong-opcode")) {
        reply(adev, APR_BASIC_RSP_RESULT, active_token,
              AFE_CMD_REMOTE_LPASS_CORE_HW_DEVOTE_REQUEST, 1, 8);
    } else if (!strcmp(scenario, "short-vote") || !strcmp(scenario, "empty-vote")) {
        reply(adev, AFE_CMD_RSP_REMOTE_LPASS_CORE_HW_VOTE_REQUEST, active_token,
              handle_value, 0, !strcmp(scenario, "empty-vote") ? 0 : 3);
    } else if (!strcmp(scenario, "short-basic")) {
        reply(adev, APR_BASIC_RSP_RESULT, active_token, pkt->hdr.opcode, 0x16, 4);
    } else {
        if (!strcmp(scenario, "stale")) {
            assert(active_token != old_token);
            reply(adev, AFE_CMD_RSP_REMOTE_LPASS_CORE_HW_VOTE_REQUEST, old_token, 0xbad, 0, 4);
        }
        if (!strcmp(scenario, "basic-ack"))
            reply(adev, APR_BASIC_RSP_RESULT, active_token, pkt->hdr.opcode, 0, 8);
        if (!strcmp(scenario, "port-reply"))
            reply(adev, APR_BASIC_RSP_RESULT, AFE_CLK_TOKEN, AFE_SVC_CMD_SET_PARAM, 0, 8);
        reply(adev, AFE_CMD_RSP_REMOTE_LPASS_CORE_HW_VOTE_REQUEST, active_token,
              !strcmp(scenario, "zero-handle") ? 0 :
              handle_value + !strcmp(scenario, "handoff-inner"), 0xdeadbeef, 4);
        if (!strcmp(scenario, "duplicate"))
            reply(adev, AFE_CMD_RSP_REMOTE_LPASS_CORE_HW_VOTE_REQUEST, active_token,
                  0xbad, 0, 4);
    }
    return 1;
}

static struct device *handoff_clock;
static void next_clock_vote(void)
{
    u32 handle = 0;
    unlock_hook = NULL;
    scenario = "handoff-inner";
    assert(q6afe_vote_lpass_core_hw(handoff_clock, 4, "audio", &handle) == 0);
    assert(handle == handle_value + 1);
    scenario = "handoff";
}

int main(int argc, char **argv)
{
    struct q6afe afe = {0};
    struct apr_device adev = {.dev = {.data = &afe}};
    struct device clock = {.parent = &adev.dev};
    u32 handle = 0;
    int ret;
    assert(argc == 2);
    scenario = argv[1];
    afe.apr = &adev;
    afe.dev = &adev.dev;
    if (!strcmp(scenario, "handoff")) {
        handoff_clock = &clock;
        unlock_hook = next_clock_vote;
    }
    if (!strcmp(scenario, "cycles")) {
        for (int i = 0; i < 100; ++i) {
            assert(q6afe_vote_lpass_core_hw(&clock, 3, "core", &handle) == 0);
            assert(handle == handle_value);
            assert(q6afe_unvote_lpass_core_hw(&clock, 3, handle) == 0);
            assert(sent_handle == handle && sent_block == 3);
        }
    }
    if (!strcmp(scenario, "stale")) {
        scenario = "timeout";
        assert(q6afe_vote_lpass_core_hw(&clock, 3, "core", &handle) == -ETIMEDOUT);
        scenario = "stale";
    }
    if (!strncmp(scenario, "release", 7)) {
        ret = q6afe_unvote_lpass_core_hw(&clock, 3, handle_value);
        assert(sent_handle == handle_value && sent_block == 3);
        assert(ret == (!strcmp(scenario, "release-error") ? -EINVAL :
                       !strcmp(scenario, "release-timeout") ? -ETIMEDOUT : 0));
    } else {
        ret = q6afe_vote_lpass_core_hw(&clock, 3, "core", &handle);
        if (!strcmp(scenario, "reject")) {
            assert(ret == -EINVAL && handle == 0);
        } else if (!strcmp(scenario, "send-error")) {
            assert(ret == -EPIPE && handle == 0);
        } else if (!strcmp(scenario, "short-vote") || !strcmp(scenario, "empty-vote") ||
                   !strcmp(scenario, "zero-handle")) {
            assert(ret == -EPROTO && handle == 0);
        } else if (!strcmp(scenario, "timeout") || !strcmp(scenario, "wrong-token") ||
                   !strcmp(scenario, "wrong-opcode") || !strcmp(scenario, "short-basic")) {
            assert(ret == -ETIMEDOUT && handle == 0);
        } else {
            assert(ret == 0);
            assert(handle == handle_value);
        }
    }
    assert(!afe.lock.held);
    printf("PASS %s (sent=%d replies=%d)\n", argv[1], sends, delivered);
}
