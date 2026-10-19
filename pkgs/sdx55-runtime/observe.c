// SPDX-License-Identifier: MIT
// One-shot QRTR service discovery experiment. Never serves requested files.
#define _GNU_SOURCE
#include <assert.h>
#include <endian.h>
#include <errno.h>
#include <linux/qrtr.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "device.h"

static int64_t now_ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1;
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// Log firmware paths and three exact public runtime paths; never payloads.
static int request(const unsigned char *b, size_t n, unsigned *op,
                   char path[257])
{
    if (n < 4) return -1;
    *op = (unsigned)b[0] * 256 + b[1];
    if (*op != 1 && *op != 2) return -1;
    const unsigned char *end = memchr(b + 2, 0, n - 2);
    if (!end || end == b + 2 || end - (b + 2) > 256) return -1;
    size_t len = (size_t)(end - (b + 2));
    size_t remaining = n - (size_t)(end + 1 - b);
    if (remaining < 6 || memcmp(end + 1, "octet\0", 6)) return -1;
    for (size_t i = 0; i < len; i++) {
        unsigned c = b[i + 2];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '/' || c == '.' ||
              c == '_' || c == '-')) return -1;
    }
    memcpy(path, b + 2, len);
    path[len] = 0;
    if (strstr(path, "..")) return -1;
    if (strncmp(path, "/readonly/firmware/", 19) &&
        strncmp(path, "/readonly/vendor/firmware/", 26) &&
        strcmp(path, "/readwrite/server_check.txt") &&
        strcmp(path, "/readwrite/mcfg.tmp") &&
        strcmp(path, "/readwrite/ota_firewall/ruleset"))
        strcpy(path, "[non-firmware-path-redacted]");
    return 0;
}

static struct qrtr_ctrl_pkt advertisement(uint32_t node, uint32_t port)
{
    struct qrtr_ctrl_pkt p = {0};
    p.cmd = htole32(QRTR_TYPE_NEW_SERVER);
    p.server.service = htole32(4096);
    p.server.instance = htole32(3); // version 3, instance 0
    p.server.node = htole32(node);
    p.server.port = htole32(port);
    return p;
}

static void self_test(void)
{
    device_tests();
    unsigned op; char path[257];
    static const unsigned char good[] = "\0\1/readonly/firmware/image/modem.mdt\0octet\0";
    assert(request(good, sizeof(good) - 1, &op, path) == 0 && op == 1);
    assert(!strcmp(path, "/readonly/firmware/image/modem.mdt"));
    for (size_t i = 0; i < sizeof(good) - 1; i++)
        assert(request(good, i, &op, path) == -1);
    static const unsigned char secret[] = "\0\2/readwrite/private\0octet\0";
    assert(request(secret, sizeof(secret) - 1, &op, path) == 0 && op == 2);
    assert(!strcmp(path, "[non-firmware-path-redacted]"));
    static const unsigned char cache[] = "\0\1/readwrite/mcfg.tmp\0octet\0";
    assert(!request(cache, sizeof(cache)-1, &op, path));
    assert(!strcmp(path, "/readwrite/mcfg.tmp"));
    static const unsigned char firewall[] = "\0\1/readwrite/ota_firewall/ruleset\0octet\0";
    assert(!request(firewall, sizeof(firewall)-1, &op, path));
    assert(!strcmp(path, "/readwrite/ota_firewall/ruleset"));
    static const unsigned char suffix[] = "\0\1/readwrite/mcfg.tmp.private\0octet\0";
    assert(!request(suffix, sizeof(suffix)-1, &op, path));
    assert(!strcmp(path, "[non-firmware-path-redacted]"));
    static const unsigned char traversal[] = "\0\1/readonly/firmware/../private\0octet\0";
    assert(request(traversal, sizeof(traversal) - 1, &op, path) == -1);
    static const unsigned char injection[] = "\0\1/readonly/firmware/a\nBAD\0octet\0";
    assert(request(injection, sizeof(injection) - 1, &op, path) == -1);
    struct qrtr_ctrl_pkt p = advertisement(1, 1234);
    assert(sizeof(p) == 20 && le32toh(p.cmd) == 4);
    assert(le32toh(p.server.service) == 4096 && le32toh(p.server.instance) == 3);
    assert(le32toh(p.server.node) == 1 && le32toh(p.server.port) == 1234);
    puts("self-test passed: truncated packets, path redaction, injection, wire advertisement");
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--self-test")) { self_test(); return 0; }
    if (argc != 2 || strcmp(argv[1], "--observe")) {
        fputs("Usage: qrtr-tftp-observe --self-test | --observe\n", stderr);
        return 2;
    }
    if (require_supported_device()) return 2;
    struct rlimit no_core = {0, 0};
    if (setrlimit(RLIMIT_CORE, &no_core)) { perror("setrlimit"); return 1; }
    alarm(20); // independent hard lifetime bound, including transport calls
    int fd = socket(AF_QIPCRTR, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) { perror("socket"); return 1; }
    struct sockaddr_qrtr local = {.sq_family = AF_QIPCRTR};
    socklen_t sl = sizeof(local);
    if (getsockname(fd, (struct sockaddr *)&local, &sl) ||
        sl != sizeof(local) || local.sq_family != AF_QIPCRTR) {
        perror("local node discovery"); close(fd); return 1;
    }
    local.sq_port = 0;
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) ||
        getsockname(fd, (struct sockaddr *)&local, &sl) || sl != sizeof(local)) {
        perror("bind/getsockname"); close(fd); return 1;
    }
    struct sockaddr_qrtr ns = {.sq_family = AF_QIPCRTR,
                              .sq_node = local.sq_node, .sq_port = QRTR_PORT_CTRL};
    struct qrtr_ctrl_pkt p = advertisement(local.sq_node, local.sq_port);
    if (sendto(fd, &p, sizeof(p), 0, (struct sockaddr *)&ns, sizeof(ns)) != sizeof(p)) {
        perror("advertise"); close(fd); return 1;
    }
    printf("advertised service=4096 version=3 instance=0 node=%u port=%u lifetime_ms=15000\n",
           local.sq_node, local.sq_port);
    fflush(stdout);
    int64_t start = now_ms(), deadline = start + 15000;
    int rc = start < 0 ? 1 : 0;
    unsigned count = 0, packets = 0;
    while (!rc && count < 8 && packets < 128) {
        int64_t now = now_ms();
        if (now < 0) { rc = 1; break; }
        if (now >= deadline) break;
        struct pollfd pollfd = {.fd = fd, .events = POLLIN};
        int ready = poll(&pollfd, 1, (int)(deadline - now));
        if (ready < 0) { if (errno == EINTR) continue; perror("poll"); rc = 1; break; }
        if (!ready) break;
        if (!(pollfd.revents & POLLIN)) { rc = 1; break; }
        unsigned char buf[4096]; char path[257]; unsigned op;
        struct sockaddr_qrtr peer = {0}; sl = sizeof(peer);
        ssize_t n = recvfrom(fd, buf, sizeof(buf), MSG_TRUNC, (struct sockaddr *)&peer, &sl);
        if (n < 0) { if (errno == EAGAIN || errno == EINTR) continue; rc = 1; break; }
        packets++;
        if (sl != sizeof(peer) || peer.sq_family != AF_QIPCRTR ||
            peer.sq_node != 3 || peer.sq_port == QRTR_PORT_CTRL) continue;
        if ((size_t)n > sizeof(buf) || request(buf, (size_t)n, &op, path)) {
            printf("request rejected bytes=%zd\n", n);
        } else {
            printf("request node=3 opcode=%u path=%s bytes=%zd elapsed_ms=%lld\n",
                   op, path, n, (long long)(now_ms() - start));
        }
        explicit_bzero(buf, sizeof(buf));
        count++;
        fflush(stdout);
    }
    // Closing removes this socket's advertisement via QRTR DEL_CLIENT.
    close(fd);
    printf("closed requests=%u packets=%u files_served=0 responses_sent=0\n", count, packets);
    return rc;
}
