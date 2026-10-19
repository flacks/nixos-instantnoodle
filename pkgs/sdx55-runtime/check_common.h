// SPDX-License-Identifier: MIT
// Temporary in-memory implementation of only the stock TFTP server check.
// No filesystem calls. No firmware, EFS, NV, or arbitrary payload handling.
#define main observe_main
#include "observe.c"
#undef main

struct opts { unsigned char reply[256]; size_t len; int unlink; };

static int options(const unsigned char *b, size_t n, struct opts *o)
{
    unsigned op; char path[257];
    memset(o, 0, sizeof(*o)); o->reply[1] = 6; o->len = 2;
    if (request(b, n, &op, path) || op != 2 ||
        strcmp(path, "/readwrite/server_check.txt")) return -1;
    const unsigned char *p = memchr(b + 2, 0, n - 2) + 1 + 6;
    unsigned seen = 0;
    while (p < b + n) {
        const unsigned char *k = p, *end = memchr(p, 0, b + n - p);
        if (!end || end == p || end - p > 16) return -1;
        size_t kn = end - k; p = end + 1;
        end = memchr(p, 0, b + n - p);
        if (!end || end == p || end - p > 5) return -1;
        unsigned value = 0;
        for (const unsigned char *v = p; v < end; v++) {
            if (*v < '0' || *v > '9') return -1;
            value = value * 10 + *v - '0';
        }
        unsigned bit;
        if (kn == 7 && !memcmp(k, "blksize", kn)) {
            bit = 1; if (value < 8 || value > 65464) return -1;
        } else if (kn == 5 && !memcmp(k, "wsize", kn)) {
            bit = 2; if (value > 32) return -1;
        } else if (kn == 9 && !memcmp(k, "timeoutms", kn)) {
            bit = 4; if (value < 100 || value > 5000) return -1;
        } else if (kn == 7 && !memcmp(k, "timeout", kn)) {
            bit = 8; if (value < 1 || value > 5) return -1;
        } else if (kn == 5 && !memcmp(k, "tsize", kn)) {
            bit = 16; if (value != 5) return -1;
        } else if (kn == 6 && !memcmp(k, "unlink", kn)) {
            bit = 32; if (value > 1) return -1; o->unlink = 1;
        } else return -1;
        if (seen & bit) return -1;
        seen |= bit;
        size_t pair = end + 1 - k;
        if (o->len + pair > sizeof(o->reply)) return -1;
        memcpy(o->reply + o->len, k, pair);
        if (bit == 32) o->reply[o->len + kn + 1] = '0';
        o->len += pair; p = end + 1;
    }
    return 0;
}

static int check_data(const unsigned char *b, size_t n)
{
    static const unsigned char expected[] = {0,3,0,1,'h','e','l','l','o'};
    return n == sizeof(expected) && !memcmp(b, expected, sizeof(expected));
}

static int bound_socket(struct sockaddr_qrtr *local)
{
    int fd = socket(AF_QIPCRTR, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    socklen_t n = sizeof(*local);
    if (fd < 0) return -1;
    memset(local, 0, sizeof(*local));
    if (getsockname(fd, (struct sockaddr *)local, &n) || n != sizeof(*local)) goto fail;
    local->sq_port = 0;
    if (bind(fd, (struct sockaddr *)local, sizeof(*local)) ||
        getsockname(fd, (struct sockaddr *)local, &n)) goto fail;
    return fd;
fail:
    close(fd); return -1;
}

static int same_peer(const struct sockaddr_qrtr *a, socklen_t len,
                     const struct sockaddr_qrtr *b)
{
    return len == sizeof(*a) && a->sq_family == AF_QIPCRTR &&
           a->sq_node == b->sq_node && a->sq_port == b->sq_port;
}

static int exchange(const struct sockaddr_qrtr *peer, const struct opts *o,
                    int *exists, int64_t deadline)
{
    struct sockaddr_qrtr local;
    int fd = bound_socket(&local), ok = 0;
    if (fd < 0) return -1;
    if (connect(fd, (const struct sockaddr *)peer, sizeof(*peer))) goto done;
    static const unsigned char ack0[] = {0,4,0,0}, ack1[] = {0,4,0,1};
    static const unsigned char missing[] = {0,5,0,1,'a','b','s','e','n','t',0};
    if (o->unlink) {
        const void *reply = *exists ? (const void *)o->reply : (const void *)missing;
        size_t len = *exists ? o->len : sizeof(missing);
        if (send(fd, reply, len, 0) == (ssize_t)len) {
            printf("server-check unlink existed=%d memory-only=1\n", *exists);
            *exists = 0; ok = 1;
        }
        goto done;
    }
    for (unsigned attempt = 0; attempt < 3 && now_ms() < deadline; attempt++) {
        const void *reply = o->len > 2 ? (const void *)o->reply : (const void *)ack0;
        size_t len = o->len > 2 ? o->len : sizeof(ack0);
        if (send(fd, reply, len, 0) != (ssize_t)len) goto done;
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int ready = poll(&p, 1, 1000);
        if (ready < 0) goto done;
        if (!ready) continue;
        unsigned char data[32] = {0};
        struct sockaddr_qrtr sender = {0}; socklen_t sl = sizeof(sender);
        ssize_t n = recvfrom(fd, data, sizeof(data), MSG_TRUNC,
                             (struct sockaddr *)&sender, &sl);
        if (!same_peer(&sender, sl, peer)) {
            explicit_bzero(data, sizeof(data)); continue;
        }
        if (n < 0 || !check_data(data, (size_t)n)) {
            explicit_bzero(data, sizeof(data));
            puts("server-check data rejected; no payload logged"); goto done;
        }
        explicit_bzero(data, sizeof(data));
        if (send(fd, ack1, sizeof(ack1), 0) != sizeof(ack1)) goto done;
        *exists = 1; ok = 1;
        puts("server-check verified literal hello and ACKed block=1 memory-only=1");
        break;
    }
done:
    close(fd); return ok ? 0 : -1;
}

static void check_tests(void)
{
    self_test(); struct opts o;
    static const unsigned char good[] = "\0\2/readwrite/server_check.txt\0octet\0blksize\0" "7680\0wsize\0" "1\0timeoutms\0" "1000\0";
    assert(!options(good, sizeof(good)-1, &o) && !o.unlink && o.len > 2);
    static const unsigned char expected_oack[] = "\0\6blksize\0" "7680\0wsize\0" "1\0timeoutms\0" "1000\0";
    assert(o.len == sizeof(expected_oack)-1 && !memcmp(o.reply,expected_oack,o.len));
    static const unsigned char unlink_req[] = "\0\2/readwrite/server_check.txt\0octet\0unlink\0" "1\0";
    static const unsigned char unlink_ack[] = "\0\6unlink\0" "0\0";
    assert(!options(unlink_req,sizeof(unlink_req)-1,&o) && o.unlink);
    assert(o.len == sizeof(unlink_ack)-1 && !memcmp(o.reply,unlink_ack,o.len));
    assert(options(unlink_req,sizeof(unlink_req)-2,&o));
    static const unsigned char bad_number[] = "\0\2/readwrite/server_check.txt\0octet\0blksize\0" "7\0";
    assert(options(bad_number,sizeof(bad_number)-1,&o));
    static const unsigned char non_number[] = "\0\2/readwrite/server_check.txt\0octet\0wsize\0" "x\0";
    assert(options(non_number,sizeof(non_number)-1,&o));
    static const unsigned char bad[] = "\0\2/readwrite/server_check.txt\0octet\0seek\0" "0\0";
    assert(options(bad, sizeof(bad)-1, &o));
    static const unsigned char duplicate[] = "\0\2/readwrite/server_check.txt\0octet\0wsize\0" "1\0wsize\0" "1\0";
    assert(options(duplicate, sizeof(duplicate)-1, &o));
    static const unsigned char other[] = "\0\2/readwrite/private\0octet\0";
    assert(options(other, sizeof(other)-1, &o));
    const unsigned char data[] = {0,3,0,1,'h','e','l','l','o'};
    for (size_t n=0; n<sizeof(data); n++) assert(!check_data(data,n));
    assert(check_data(data,sizeof(data)) && !check_data(data,100));
    unsigned char wrong[sizeof(data)]; memcpy(wrong,data,sizeof(data));
    wrong[3]=2; assert(!check_data(wrong,sizeof(wrong)));
    wrong[3]=1; wrong[4]='X'; assert(!check_data(wrong,sizeof(wrong)));
    struct sockaddr_qrtr a={.sq_family=AF_QIPCRTR,.sq_node=3,.sq_port=123};
    struct sockaddr_qrtr b=a;
    assert(same_peer(&a,sizeof(a),&b));
    a.sq_node=2; assert(!same_peer(&a,sizeof(a),&b));
    a=b; a.sq_port++; assert(!same_peer(&a,sizeof(a),&b));
    a=b; a.sq_family=0; assert(!same_peer(&a,sizeof(a),&b));
    assert(!same_peer(&b,sizeof(b)-1,&b));
    puts("memory-check tests passed: exact path/data, option allowlist, duplicates, truncation");
}
