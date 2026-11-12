"""Execute the real module entry/exit with fake, counted kernel boundaries.

This checks admission and balanced references, not kernel ABI or hardware.
The separate native Kbuild uses the full exact kernel headers and symvers.
"""
import os
from pathlib import Path
import resource
import shlex
import subprocess
import tempfile
import unittest

COMPAT = r'''
#ifndef REQUEST_TEST_API_H
#define REQUEST_TEST_API_H
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <asm-generic/errno.h>
typedef uint64_t u64;
#define __init
#define __exit
#define module_param_named(a,b,c,d)
#define MODULE_PARM_DESC(a,b)
#define MODULE_LICENSE(a)
#define MODULE_AUTHOR(a)
#define MODULE_DESCRIPTION(a)
#define module_init(fn) int (*test_init)(void) = fn
#define module_exit(fn) void (*test_exit)(void) = fn
#define pr_info(...) ((void)0)
#define PCI_DEVFN(slot,fn) (((slot) << 3) | (fn))
#define to_mhi_device(p) ((struct mhi_device *)((char *)(p) - offsetof(struct mhi_device, dev)))
struct bus_type { const char *name; };
struct device_driver { const char *name; };
struct device { struct bus_type *bus; struct device_driver *driver; const char *name; int refs; };
struct pci_dev { struct device dev; unsigned vendor, device; };
struct mhi_controller { struct device *cntrl_dev; };
enum mhi_device_type { MHI_DEVICE_XFER, MHI_DEVICE_CONTROLLER };
struct mhi_device { struct mhi_controller *mhi_cntrl; struct device dev; enum mhi_device_type dev_type; };
const char *dev_name(const struct device *);
struct device *get_device(struct device *);
void put_device(struct device *);
void device_lock(struct device *);
int device_trylock(struct device *);
void device_unlock(struct device *);
struct pci_dev *pci_get_domain_bus_and_slot(int, unsigned, unsigned);
void pci_dev_put(struct pci_dev *);
int device_for_each_child(struct device *, void *, int (*)(struct device *, void *));
int mhi_recovery_operation_get(struct mhi_controller *);
void mhi_recovery_operation_put(struct mhi_controller *, int);
bool mhi_recovery_blocked(struct mhi_controller *);
u64 mhi_recovery_context_generation(struct mhi_controller *);
int mhi_recovery_request_generation(struct mhi_controller *, u64);
#endif
'''

HARNESS = r'''
#include "compat.h"
#include "request.c"
static struct bus_type mhi_bus = { "mhi" }, foreign_bus = { "other" };
static struct device_driver pci_driver = { "mhi-pci-generic" }, wrong_driver = { "other" };
static struct pci_dev pci;
static struct device foreign_parent;
static struct mhi_controller controller;
static struct mhi_device child, duplicate;
static struct device *children[2];
static int child_count = 1, lookup_count, pci_refs, leases, requests;
static bool device_locked, lock_available = true;
static int lease_token = 7, request_result;
static bool pci_present = true, blocked;
static u64 generation = 1;
const char *dev_name(const struct device *dev) { return dev->name; }
struct device *get_device(struct device *dev) { dev->refs++; return dev; }
void put_device(struct device *dev) { assert(dev->refs > 1); dev->refs--; }
struct pci_dev *pci_get_domain_bus_and_slot(int domain, unsigned bus, unsigned devfn)
{
    assert(domain == 2 && bus == 1 && devfn == 0);
    lookup_count++;
    if (!pci_present) return NULL;
    pci_refs++;
    return &pci;
}
void pci_dev_put(struct pci_dev *dev) { assert(dev == &pci && pci_refs == 1); pci_refs--; }
void device_lock(struct device *dev)
{ assert(dev == &pci.dev && pci_refs == 1 && !device_locked && lock_available); device_locked = true; }
int device_trylock(struct device *dev)
{ if (!lock_available) return 0; device_lock(dev); return 1; }
void device_unlock(struct device *dev)
{ assert(dev == &pci.dev && device_locked); device_locked = false; }
int device_for_each_child(struct device *parent, void *data, int (*fn)(struct device *, void *))
{
    assert(parent == &pci.dev && device_locked);
    for (int i = 0; i < child_count; i++) { int ret = fn(children[i], data); if (ret) return ret; }
    return 0;
}
int mhi_recovery_operation_get(struct mhi_controller *ctrl)
{
    assert(ctrl == &controller && device_locked);
    if (lease_token > 0) { assert(!leases); leases++; }
    return lease_token;
}
void mhi_recovery_operation_put(struct mhi_controller *ctrl, int token)
{ assert(ctrl == &controller && token == lease_token && leases == 1); leases--; }
bool mhi_recovery_blocked(struct mhi_controller *ctrl)
{ assert(ctrl == &controller && leases == 1); return blocked; }
u64 mhi_recovery_context_generation(struct mhi_controller *ctrl)
{ assert(ctrl == &controller && leases == 1); return generation; }
int mhi_recovery_request_generation(struct mhi_controller *ctrl, u64 epoch)
{
    assert(ctrl == &controller && leases == 1 && epoch == 1 && device_locked);
    requests++;
    assert(requests == 1);
    return request_result;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *mode = argv[1];
    int expected = 0, expected_requests = 0;
    pci.vendor = 0x17cb; pci.device = 0x0306;
    pci.dev.driver = &pci_driver;
    controller.cntrl_dev = &pci.dev;
    child.mhi_cntrl = &controller; child.dev_type = MHI_DEVICE_CONTROLLER;
    child.dev.bus = &mhi_bus; child.dev.name = "mhi1"; child.dev.refs = 1;
    duplicate = child;
    children[0] = &child.dev; children[1] = &duplicate.dev;
    armed = true; expected_generation = 1; expected_controller = "mhi1";
    if (!strcmp(mode, "default")) armed = false;
    else if (!strcmp(mode, "missing-generation")) { expected_generation = 0; expected = -EINVAL; }
    else if (!strcmp(mode, "missing-controller")) { expected_controller = NULL; expected = -EINVAL; }
    else if (!strcmp(mode, "no-pci")) { pci_present = false; expected = -ENODEV; }
    else if (!strcmp(mode, "busy-device")) { lock_available = false; expected = -EBUSY; }
    else if (!strcmp(mode, "wrong-vendor")) { pci.vendor = 0x1234; expected = -ENODEV; }
    else if (!strcmp(mode, "wrong-device")) { pci.device = 0x1234; expected = -ENODEV; }
    else if (!strcmp(mode, "no-driver")) { pci.dev.driver = NULL; expected = -ENODEV; }
    else if (!strcmp(mode, "wrong-driver")) { pci.dev.driver = &wrong_driver; expected = -ENODEV; }
    else if (!strcmp(mode, "no-controller")) { child_count = 0; expected = -ENODEV; }
    else if (!strcmp(mode, "wrong-bus")) { child.dev.bus = &foreign_bus; expected = -ENODEV; }
    else if (!strcmp(mode, "wrong-type")) { child.dev_type = MHI_DEVICE_XFER; expected = -ENODEV; }
    else if (!strcmp(mode, "foreign-parent")) { controller.cntrl_dev = &foreign_parent; expected = -ENODEV; }
    else if (!strcmp(mode, "null-controller")) { child.mhi_cntrl = NULL; expected = -ENODEV; }
    else if (!strcmp(mode, "wrong-controller-name")) { expected_controller = "mhi999"; expected = -ENODEV; }
    else if (!strcmp(mode, "ambiguous")) { child_count = 2; expected = -EEXIST; }
    else if (!strcmp(mode, "detached")) { lease_token = -ESHUTDOWN; expected = -ESHUTDOWN; }
    else if (!strcmp(mode, "no-owner")) { lease_token = 0; expected = -EOPNOTSUPP; }
    else if (!strcmp(mode, "blocked")) { blocked = true; expected = -EBUSY; }
    else if (!strcmp(mode, "stale")) { generation = 2; expected = -ESTALE; }
    else if (!strcmp(mode, "request-rejected")) { request_result = -ESTALE; expected = -ESTALE; expected_requests = 1; }
    else if (!strcmp(mode, "valid")) expected_requests = 1;
    else abort();
    int rc = test_init();
    assert(rc == expected);
    assert(result == expected && applied == (expected_requests == 1 && expected == 0));
    assert(requests == expected_requests);
    assert(!leases && !pci_refs && !device_locked && child.dev.refs == 1 && duplicate.dev.refs == 1);
    if (!armed || !expected_generation || !expected_controller) assert(!lookup_count);
    else assert(lookup_count == 1);
    test_exit();
    assert(requests == expected_requests && !leases && !pci_refs);
    return 0;
}
'''

CASES = ["default", "missing-generation", "missing-controller", "no-pci", "busy-device",
         "wrong-vendor", "wrong-device", "no-driver", "wrong-driver", "no-controller", "wrong-bus", "wrong-type",
         "foreign-parent", "null-controller", "wrong-controller-name", "ambiguous", "detached", "no-owner", "blocked", "stale",
         "request-rejected", "valid"]


class RequestTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        cls.temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temporary.cleanup)
        root = Path(cls.temporary.name)
        (root / "linux").mkdir()
        (root / "compat.h").write_text(COMPAT)
        for name in ("device.h", "device/driver.h", "errno.h", "init.h", "mhi.h", "mhi-recovery-client.h",
                     "module.h", "pci.h", "string.h"):
            (root / "linux" / name).parent.mkdir(parents=True, exist_ok=True)
            (root / "linux" / name).write_text('#include "compat.h"\n')
        (root / "internal.h").write_text('#include "compat.h"\n')
        (root / "request.c").write_bytes(Path(__file__).with_name("request.c").read_bytes())
        (root / "harness.c").write_text(HARNESS)
        cls.binary = root / "harness"
        command = [*shlex.split(os.environ.get("CC", "cc")), "-std=gnu11", "-Wall", "-Wextra",
                   "-Werror", "-I", str(root), str(root / "harness.c"), "-o", str(cls.binary)]
        subprocess.run(command, check=True, capture_output=True, text=True)


def case_test(case):
    def test(self):
        result = subprocess.run([str(self.binary), case], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, case + ": " + result.stderr)
    return test


for case in CASES:
    setattr(RequestTests, "test_" + case.replace("-", "_"), case_test(case))

if __name__ == "__main__":
    unittest.main()
