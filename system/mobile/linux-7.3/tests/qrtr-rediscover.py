"""Compile and exercise the actual SDX55 rediscovery callback without hardware."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]).read_text()
assert ".dev_groups = qrtr_mhi_groups," in source
assert "static DEVICE_ATTR_WO(rediscover);" in source
assert ".is_visible = qrtr_mhi_visible," in source
start = source.index("static bool qrtr_mhi_embedded(")
functions = source[start:source.index("static DEVICE_ATTR_WO(rediscover);", start)]
fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <sys/types.h>
#include <stdatomic.h>
typedef unsigned long long u64;
typedef unsigned short umode_t;
struct device_attribute { int unused; };
struct attribute { umode_t mode; };
struct mhi_controller { const char *name; bool recovery, blocked; u64 gen; };
struct mhi_device { struct mhi_controller *mhi_cntrl; u64 recovery_generation; bool recovery_retired; };
struct qrtr_endpoint { int hellos; };
struct qrtr_mhi_dev {
    struct mhi_device *mhi_dev;
    struct qrtr_endpoint ep;
    atomic_int hello_pending, rediscovered;
    bool needs_prepare;
};
struct device { struct qrtr_mhi_dev *data; };
struct kobject { struct device *dev; };
#define READ_ONCE(x) (x)
#define dev_get_drvdata(d) ((d)->data)
#define kobj_to_dev(k) ((k)->dev)
#define atomic_read(p) atomic_load(p)
#define atomic_xchg(p, v) atomic_exchange((p), (v))
#define mhi_recovery_blocked(c) ((c)->blocked)
#define mhi_recovery_context_generation(c) ((c)->gen)
static int leases, token = 2;
static int mhi_recovery_operation_get(struct mhi_controller *c)
{
    assert(c->recovery);
    leases += token > 0;
    return token;
}
static void mhi_recovery_operation_put(struct mhi_controller *c, int t)
{
    assert(c->recovery && t > 0 && t == token && leases == 1);
    leases--;
}
static void qrtr_endpoint_hello(struct qrtr_endpoint *ep)
{
    assert(leases == 1);
    ep->hellos++;
}
""" + functions + r"""
int main(void)
{
    struct mhi_controller c = { "embedded-sdx55m", true, false, 12 };
    struct mhi_device m = { &c, 12, false };
    struct qrtr_mhi_dev q = { .mhi_dev = &m };
    struct device d = { &q };
    struct kobject k = { &d };
    struct attribute attr = { 0200 };
#define REJECT(s) do { \
    assert(rediscover_store(&d, NULL, (s), sizeof(s)-1) < 0); \
    assert(!q.ep.hellos && !leases && !q.rediscovered); \
} while (0)
    assert(qrtr_mhi_visible(&k, &attr, 0) == 0200);
    REJECT("12"); REJECT("012\n"); REJECT("12\n\0x"); REJECT("11\n"); REJECT("13\n");
    c.name = "qca6390";
    assert(!qrtr_mhi_visible(&k, &attr, 0)); REJECT("12\n");
    c.name = NULL; REJECT("12\n");
    c.name = "embedded-sdx55m"; c.recovery = false;
    assert(!qrtr_mhi_visible(&k, &attr, 0)); REJECT("12\n");
    c.recovery = true; token = -EBUSY; REJECT("12\n");
    token = 0; REJECT("12\n"); token = 2;
    c.gen = 13; REJECT("12\n"); REJECT("13\n"); c.gen = 12;
    c.blocked = true; REJECT("12\n"); c.blocked = false;
    m.recovery_retired = true; REJECT("12\n"); m.recovery_retired = false;
    q.needs_prepare = true; REJECT("12\n"); q.needs_prepare = false;
    q.hello_pending = 1; REJECT("12\n"); q.hello_pending = 0;
    c.gen = m.recovery_generation = 0; REJECT("0\n");
    c.gen = m.recovery_generation = 12;
    assert(rediscover_store(&d, NULL, "12\n", 3) == 3);
    assert(rediscover_store(&d, NULL, "12\n", 3) == -EALREADY);
    assert(q.ep.hellos == 1 && !leases);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "rediscover.c"
    path.write_text(fixture)
    exe = path.with_suffix("")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Werror",
                    str(path), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS: generation-bound QRTR discovery, stale owners, Wi-Fi exclusion and duplicate writes")
