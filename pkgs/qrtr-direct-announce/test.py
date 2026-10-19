#!/usr/bin/env python3
"""Compile the actual packet guard with adversarial inputs, in host tmpfs."""

import json
import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    source = (Path(sys.argv[1]) / "share/qrtr-announce/af_qrtr.c").read_text()
    start = source.index("static int qrtr_remote_server_type(")
    end = source.index("\n}\n", start) + len("\n}\n")
    helper = source[start:end]
    fixture = (
        r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
#define CAP_NET_ADMIN 12
#define QRTR_TYPE_NEW_SERVER 4
#define QRTR_TYPE_DEL_SERVER 5
#define le32_to_cpu(x) (x)
static bool privileged = true;
static bool capable(int cap) { assert(cap == CAP_NET_ADMIN); return privileged; }
struct sk_buff { unsigned int len; unsigned char *data; };
struct sockaddr_qrtr { uint16_t family; u32 sq_node, sq_port; };
struct qrtr_ctrl_pkt { u32 cmd; struct { u32 service, instance, node, port; } server; };
"""
        + helper
        + r"""
int main(void)
{
    struct qrtr_ctrl_pkt pkt = {4, {66, 0x4a01, 1, 17000}};
    struct sockaddr_qrtr from = {42, 1, 17000};
    struct sk_buff skb = {sizeof(pkt), (unsigned char *)&pkt};
    assert(qrtr_remote_server_type(&skb, &from) == 4);
    pkt.cmd = 5;
    assert(qrtr_remote_server_type(&skb, &from) == 5);
    privileged = false;
    assert(qrtr_remote_server_type(&skb, &from) == -EPERM);
    privileged = true;
    for (unsigned int n = 0; n < sizeof(pkt); n++) {
        skb.len = n;
        assert(qrtr_remote_server_type(&skb, &from) == -EINVAL);
    }
    skb.len = sizeof(pkt) + 1;
    assert(qrtr_remote_server_type(&skb, &from) == -EINVAL);
    skb.len = sizeof(pkt);
    for (u32 cmd = 0; cmd < 20; cmd++) {
        pkt.cmd = cmd;
        if (cmd != 4 && cmd != 5)
            assert(qrtr_remote_server_type(&skb, &from) == -EINVAL);
    }
    pkt.cmd = 4;
    pkt.server.node = 5;
    assert(qrtr_remote_server_type(&skb, &from) == -EINVAL);
    pkt.server.node = 1;
    pkt.server.port++;
    assert(qrtr_remote_server_type(&skb, &from) == -EINVAL);
    pkt.server.port--;
    pkt.server.service = 0;
    assert(qrtr_remote_server_type(&skb, &from) == -EINVAL);
    pkt.server.service = 66;
    assert(qrtr_remote_server_type(&skb, &from) == 4);
    return 0;
}
"""
    )
    with tempfile.TemporaryDirectory(prefix="oneplus8-qrtr-", dir="/dev/shm") as td:
        root = Path(td)
        (root / "guard.c").write_text(fixture)
        subprocess.run(
            [
                "cc",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                str(root / "guard.c"),
                "-o",
                str(root / "guard"),
            ],
            check=True,
        )
        subprocess.run([str(root / "guard")], check=True)
    result = {
        "actual_guard_compiled": True,
        "sanitizers": True,
        "checks": [
            "announce",
            "withdraw",
            "capability",
            "all_short_sizes",
            "oversized",
            "unsupported_commands",
            "foreign_node",
            "foreign_port",
            "zero_service",
        ],
    }
    print(json.dumps(result))


if __name__ == "__main__":
    main()
