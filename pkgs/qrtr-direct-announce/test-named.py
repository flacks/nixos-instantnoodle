#!/usr/bin/env python3
"""Exercise the actual QRTR receive routine with synthetic packet headers."""

import re
import subprocess
import sys
import tempfile
from pathlib import Path

source = (Path(sys.argv[1]) / "share/qrtr-announce/af_qrtr.c").read_text()
structs = "\n".join(
    re.search(r"struct " + name + r" \{.*?\}(?: __packed)?;", source, re.DOTALL)[0]
    for name in ("qrtr_hdr_v1", "qrtr_hdr_v2", "qrtr_cb")
)
start = source.index("int qrtr_endpoint_post(")
end = source.index("EXPORT_SYMBOL_GPL(qrtr_endpoint_post);", start)
lookup_start = source.index("static struct qrtr_sock *qrtr_named_port_lookup(")
lookup_end = source.index("/**\n * qrtr_endpoint_post()", lookup_start)
register_start = source.index("static int qrtr_named_port_register(")
register_end = source.index("static int qrtr_sendmsg(", register_start)
helpers = source[lookup_start:lookup_end] + source[register_start:register_end]
fixture = (
    r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t __le16, u16;
typedef uint32_t u32, __le32;
typedef uint64_t u64;
typedef int spinlock_t;
#define __packed __attribute__((packed))
#define le32_to_cpu(x) (x)
#define le16_to_cpu(x) (x)
#define GFP_ATOMIC 0
#define __GFP_NOWARN 0
#define QRTR_PROTO_VER_1 1
#define QRTR_PROTO_VER_2 3
#define QRTR_FLAGS_CONFIRM_RX 1
#define QRTR_TYPE_EXIT 8
#define QRTR_TYPE_DATA 1
#define QRTR_TYPE_NEW_SERVER 4
#define QRTR_TYPE_RESUME_TX 7
#define QRTR_PORT_CTRL 0xfffffffeU
#define QRTR_PORT_CTRL_LEGACY 0xffffU
#define ALIGN(x,a) (((x)+(a)-1)&~((a)-1))
static char logline[512];
#define pr_err(...) ((void)0)
#define pr_debug_ratelimited(...) snprintf(logline, sizeof(logline), __VA_ARGS__)
struct qrtr_node { u32 nid; };
struct qrtr_endpoint { struct qrtr_node *node; };
struct qrtr_sock { int sk; struct { u32 sq_node, sq_port; } us; spinlock_t named_lock; u64 named_service; u32 named_node; };
struct qrtr_ctrl_pkt { u32 cmd; struct { u32 service, instance, node, port; } server; };
struct sk_buff { _Alignas(8) unsigned char cb[64]; unsigned char data[4096]; };
static bool listening, queue_fails;
static struct qrtr_sock ipc, ipc2;
static struct qrtr_sock *ports[] = {&ipc, &ipc2};
static bool visible[] = {true, true};
static int refs;
#define rcu_read_lock() ((void)0)
#define rcu_read_unlock() ((void)0)
#define xa_for_each(array, index, sock) for ((index) = 0; (index) < 2; (index)++) if (visible[index] && ((sock) = ports[index]))
#define spin_lock_irqsave(lock, flags) do { assert(*(lock) == 0); *(lock) = 1; (flags) = 0; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { assert(*(lock) == 1); *(lock) = 0; (void)(flags); } while (0)
static void sock_hold(int *sk) { (void)sk; refs++; }
static void sock_put(int *sk) { (void)sk; assert(refs > 0); refs--; }
static struct sk_buff *queued;
static void * __netdev_alloc_skb(void *dev, size_t n, int flags)
{ (void)dev; (void)n; (void)flags; return malloc(sizeof(struct sk_buff)); }
static void kfree_skb(struct sk_buff *skb) { free(skb); }
static void skb_put_data(struct sk_buff *skb, const void *data, size_t n)
{ assert(n <= sizeof(skb->data)); memcpy(skb->data, data, n); }
static void qrtr_node_assign(struct qrtr_node *node, u32 id) { (void)node; (void)id; }
static struct qrtr_sock *qrtr_port_lookup(u32 port)
{ (void)port; if (!listening) return NULL; sock_hold(&ipc.sk); return &ipc; }
static void qrtr_port_put(struct qrtr_sock *sock) { assert(sock == &ipc); sock_put(&sock->sk); }
static void qrtr_tx_resume(struct qrtr_node *node, struct sk_buff *skb)
{ (void)node; free(skb); }
static int sock_queue_rcv_skb(int *sock, struct sk_buff *skb)
{ assert(sock == &ipc.sk); if (queue_fails) return -ENOBUFS; queued = skb; return 0; }
"""
    + structs
    + "\n"
    + helpers
    + source[start:end]
    + r"""
int main(void)
{
    struct qrtr_node node = {2};
    struct qrtr_endpoint ep = {&node};
    unsigned char raw[132] = {0};
    struct qrtr_hdr_v1 *v1 = (void *)raw;
    *v1 = (struct qrtr_hdr_v1){1, 1, 3, 76, 1, 100, 1, 16422};
    memset(raw + 32, 0xa5, 100);
    assert(qrtr_endpoint_post(&ep, raw, sizeof(raw)) == -EINVAL);
    assert(strstr(logline, "no local port: ver 1 type 1 src 3:76 dst 1:16422 len 132 size 100 confirm 1"));
    listening = true;
    logline[0] = 0;
    assert(qrtr_endpoint_post(&ep, raw, sizeof(raw)) == 0);
    assert(!logline[0]);
    free(queued);
    queue_fails = true;
    assert(qrtr_endpoint_post(&ep, raw, sizeof(raw)) == -EINVAL);
    assert(strstr(logline, "socket queue"));
    queue_fails = false;
    v1->size = 99;
    assert(qrtr_endpoint_post(&ep, raw, sizeof(raw)) == 0);
    free(queued);
    v1->size = 101;
    assert(qrtr_endpoint_post(&ep, raw, sizeof(raw)) == -EINVAL);
    assert(strstr(logline, "reject size"));
    v1->size = 100; v1->type = 12;
    assert(qrtr_endpoint_post(&ep, raw, sizeof(raw)) == -EINVAL);
    assert(strstr(logline, "reject type"));
    v1->type = 4; v1->dst_port_id = QRTR_PORT_CTRL; v1->size = 4;
    assert(qrtr_endpoint_post(&ep, raw, 36) == -EINVAL);
    assert(strstr(logline, "control length"));
    for (size_t n = 0; n < 32; n++) {
        logline[0] = 0;
        assert(qrtr_endpoint_post(&ep, raw, n) == -EINVAL);
        assert(!logline[0]);
    }
    struct qrtr_hdr_v2 *v2 = (void *)raw;
    *v2 = (struct qrtr_hdr_v2){3, 1, 1, 0, 100, 3, 76, 1, 16422};
    listening = false;
    assert(qrtr_endpoint_post(&ep, raw, 116) == -EINVAL);
    assert(strstr(logline, "no local port: ver 3 type 1 src 3:76 dst 1:16422 len 116 size 100 confirm 1"));
    v2->optlen = 252;
    assert(qrtr_endpoint_post(&ep, raw, 116) == -EINVAL);
    assert(strstr(logline, "reject size"));
    assert(refs == 0);
    struct qrtr_ctrl_pkt announcement = {4, {4101, 2, 1, 17000}};
    ipc.us.sq_node = 1; ipc.us.sq_port = 17000;
    ipc2.us.sq_node = 1; ipc2.us.sq_port = 17001;
    *v2 = (struct qrtr_hdr_v2){3, 8, 0, 0, 100, 3, 10, 4101, 2};
    memset(raw + sizeof(*v2), 0xa5, 100);
    assert(qrtr_endpoint_post(&ep, raw, 116) == -EINVAL);
    assert(qrtr_named_port_register(&ipc, 2, &announcement, 4) == 0);
    assert(qrtr_endpoint_post(&ep, raw, 116) == 0);
    struct qrtr_cb *cb = (void *)queued->cb;
    assert(cb->type == 1 && cb->src_node == 3 && cb->src_port == 10);
    assert(cb->dst_node == 1 && cb->dst_port == 17000 && !cb->confirm_rx);
    assert(memcmp(queued->data, raw + sizeof(*v2), 100) == 0);
    free(queued); assert(refs == 0);
    v2->dst_port_id = 3;
    assert(qrtr_endpoint_post(&ep, raw, 116) == -EINVAL);
    v2->dst_port_id = 2; node.nid = 7;
    assert(qrtr_endpoint_post(&ep, raw, 116) == -EINVAL);
    node.nid = 2; v2->flags = 1;
    assert(qrtr_endpoint_post(&ep, raw, 116) == -EINVAL);
    v2->flags = 0;
    assert(qrtr_named_port_register(&ipc2, 2, &announcement, 4) == 0);
    assert(qrtr_endpoint_post(&ep, raw, 116) == -EINVAL);
    assert(refs == 0);
    assert(qrtr_named_port_register(&ipc2, 2, &announcement, 5) == 0);
    assert(qrtr_named_port_register(&ipc, 7, &announcement, 4) == -EBUSY);
    assert(qrtr_endpoint_post(&ep, raw, 116) == 0);
    free(queued); assert(refs == 0);
    assert(qrtr_named_port_register(&ipc, 2, &announcement, 5) == 0);
    assert(qrtr_endpoint_post(&ep, raw, 116) == -EINVAL);
    assert(qrtr_named_port_register(&ipc, 2, &announcement, 4) == 0);
    visible[0] = false;
    assert(qrtr_endpoint_post(&ep, raw, 116) == -EINVAL);
    assert(refs == 0);
    puts("Named delivery, payload/source preservation, instance and endpoint isolation, ambiguity, withdrawal and closed socket rejection pass");
    puts("Actual QRTR receive routine: valid v1/v2, rejection reasons, short headers, queue errors and payload exclusion pass");
}
"""
)
with tempfile.TemporaryDirectory(
    prefix="oneplus8-qrtr-named-", dir="/dev/shm"
) as directory:
    path = Path(directory)
    (path / "rx.c").write_text(fixture)
    subprocess.run(
        [
            "cc",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            str(path / "rx.c"),
            "-o",
            str(path / "rx"),
        ],
        check=True,
    )
    subprocess.run([str(path / "rx")], check=True)
