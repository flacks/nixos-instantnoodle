#!/usr/bin/env python3
"""Exercise the real lease journal with files, process death and syscall faults."""
import ctypes
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

source = Path(sys.argv.pop(1)).resolve()
assert (source / "mm-loc-policy-lease.c").is_file(), "GNSS lease journal is not implemented"

shim = r'''
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
static int fault;
static char events[256];
static unsigned count;
void test_fault(int value) { fault=value; count=0; events[0]=0; }
const char *test_events(void) { return events; }
static void event(char c) { if(count<sizeof(events)-1) { events[count++]=c; events[count]=0; } }
int __real_fsync(int fd);
int __wrap_fsync(int fd) {
    struct stat st;
    if(fstat(fd,&st)<0) return -1;
    int dir=S_ISDIR(st.st_mode);
    event(dir?'D':'F');
    if(fault==(dir?2:1)) { errno=EIO; return -1; }
    return __real_fsync(fd);
}
int __real_renameat2(int, const char *, int, const char *, unsigned);
int __wrap_renameat2(int a,const char *b,int c,const char *d,unsigned flags) {
    event('R');
    if(fault==3) { errno=EIO; return -1; }
    if(fault==4) _exit(77);
    int result=__real_renameat2(a,b,c,d,flags);
    if(!result && fault==5) _exit(77);
    return result;
}
'''

class Error(ctypes.Structure):
    _fields_ = [("domain", ctypes.c_uint), ("code", ctypes.c_int), ("message", ctypes.c_char_p)]


class JournalTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(dir=build)
        self.directory = Path(self.tmp.name)
        self.key = "a" * 64
        self.handles = []
        lib.test_fault(0)

    def tearDown(self):
        lib.test_fault(0)
        for handle in self.handles:
            lib.mm_loc_policy_lease_free(handle)
        self.tmp.cleanup()

    def invoke(self, function, *args, fail=False):
        error = ctypes.POINTER(Error)()
        value = function(*args, ctypes.byref(error))
        message = error.contents.message.decode() if error else ""
        if error:
            lib.g_error_free(error)
        if fail:
            self.assertFalse(value, message)
            self.assertTrue(message)
        else:
            self.assertTrue(value, message)
            self.assertFalse(message)
        return value

    def open(self, key=None, directory=None, fail=False):
        handle = self.invoke(lib.mm_loc_policy_lease_open,
                             os.fsencode(directory or self.directory),
                             (key or self.key).encode(), fail=fail)
        if handle:
            self.handles.append(handle)
        return handle

    def close(self, handle):
        lib.mm_loc_policy_lease_free(handle)
        self.handles.remove(handle)

    def begin(self, handle, fail=False):
        return self.invoke(lib.mm_loc_policy_lease_begin, handle, fail=fail)

    def nonce(self, handle):
        return lib.mm_loc_policy_lease_get_nonce(handle)

    def retire(self, handle, nonce, fail=False):
        return self.invoke(lib.mm_loc_policy_lease_retire, handle, nonce, fail=fail)

    @property
    def record(self):
        return self.directory / (self.key + ".lease")

    def test_intent_survives_object_replacement(self):
        first = self.open()
        self.assertIsNone(self.nonce(first))
        self.begin(first)
        nonce = self.nonce(first)
        self.assertTrue(nonce)
        self.assertEqual(lib.test_events(), b"FRD")
        self.close(first)  # Destruction must never retire restoration intent.
        second = self.open()
        self.assertEqual(self.nonce(second), nonce)
        self.retire(second, nonce)
        self.assertFalse(self.record.exists())
        self.assertIsNone(self.nonce(second))

    def test_identity_binding_is_stable_and_host_specific(self):
        def digest(host, equipment, fail=False):
            value = self.invoke(lib.mm_loc_policy_device_key, host.encode(), equipment.encode(), fail=fail)
            if not value:
                return None
            result = ctypes.string_at(value)
            lib.g_free(value)
            return result

        first = digest("a" * 32, "123456789012345")
        self.assertEqual(len(first), 64)
        self.assertEqual(first, digest("a" * 32, "123456789012345"))
        self.assertNotEqual(first, digest("b" * 32, "123456789012345"))
        self.assertNotEqual(first, digest("a" * 32, "123456789012346"))
        self.assertEqual(digest("a" * 32, "A1000000123456"), digest("a" * 32, "a1000000123456"))
        for host, equipment in [("", "123456789012345"), ("0" * 32, "123456789012345"),
                                ("a" * 32, ""), ("a" * 32, "Unknown"), ("a" * 32, "0" * 15),
                                ("a" * 32, "IMEI with whitespace"), ("not a machine ID", "123456789012345")]:
            digest(host, equipment, fail=True)

    def test_crash_before_or_after_atomic_publication(self):
        for fault in (4, 5, 0):
            with self.subTest(fault=fault):
                child = os.fork()
                if not child:
                    try:
                        handle = self.open()
                        lib.test_fault(fault)
                        self.begin(handle)
                    except BaseException:
                        os._exit(78)
                    os._exit(77)  # No free/retire: model abrupt process death.
                _, status = os.waitpid(child, 0)
                self.assertEqual(os.waitstatus_to_exitcode(status), 77)
                handle = self.open()
                if fault == 4:
                    self.assertIsNone(self.nonce(handle))
                    self.assertFalse(self.record.exists())
                else:
                    self.assertTrue(self.nonce(handle))
                    self.retire(handle, self.nonce(handle))
                self.close(handle)

    def test_failed_persistence_never_reports_success(self):
        for fault in (1, 2, 3):
            with self.subTest(fault=fault):
                handle = self.open()
                lib.test_fault(fault)
                self.begin(handle, fail=True)
                lib.test_fault(0)
                # A rename followed by failed directory sync is ambiguous.
                # Preserve that visible intent for reconciliation.
                self.assertEqual(bool(self.nonce(handle)), fault == 2)
                self.close(handle)
                handle = self.open()
                self.assertEqual(bool(self.nonce(handle)), fault == 2)
                if self.nonce(handle):
                    self.retire(handle, self.nonce(handle))
                self.close(handle)

    def test_failed_retirement_sync_can_be_retried(self):
        handle = self.open()
        self.begin(handle)
        nonce = self.nonce(handle)
        lib.test_fault(2)
        self.retire(handle, nonce, fail=True)
        self.assertEqual(self.nonce(handle), nonce)
        lib.test_fault(0)
        self.retire(handle, nonce)
        self.assertIsNone(self.nonce(handle))
        self.assertFalse(self.record.exists())

    def test_stale_callback_cannot_retire_newer_intent(self):
        handle = self.open()
        self.begin(handle)
        old = self.nonce(handle)
        self.retire(handle, old)
        self.begin(handle)
        new = self.nonce(handle)
        self.assertNotEqual(old, new)
        self.retire(handle, old, fail=True)
        self.assertEqual(self.nonce(handle), new)
        self.assertTrue(self.record.exists())

    def test_pending_intent_cannot_be_overwritten(self):
        handle = self.open()
        self.begin(handle)
        original = self.record.read_bytes()
        self.begin(handle, fail=True)
        self.assertEqual(self.record.read_bytes(), original)

    def test_other_process_cannot_take_live_device_lock(self):
        parent = self.open()
        child = os.fork()
        if not child:
            # Closing the inherited descriptor must not explicitly unlock
            # its parent's shared open-file description.
            try:
                self.close(parent)
                self.open(fail=True)
            except BaseException:
                os._exit(78)
            os._exit(0)
        _, status = os.waitpid(child, 0)
        self.assertEqual(os.waitstatus_to_exitcode(status), 0)
        self.begin(parent)

    def test_distinct_devices_are_independent(self):
        first, second = self.open(), self.open(key="b" * 64)
        self.begin(first)
        self.assertIsNone(self.nonce(second))
        self.begin(second)
        self.assertNotEqual(self.nonce(first), self.nonce(second))

    def test_invalid_identity_or_directory_is_rejected(self):
        self.open(key="../escape", fail=True)
        self.open(key="a" * 63, fail=True)
        self.directory.chmod(0o755)
        self.open(fail=True)
        self.directory.chmod(0o700)
        link = self.directory / "link"
        link.symlink_to(self.directory, target_is_directory=True)
        self.open(directory=link, fail=True)

    def test_foreign_record_is_preserved(self):
        for kind in ("malformed", "symlink", "hardlink", "permissions", "binding"):
            with self.subTest(kind=kind):
                handle = self.open()
                self.begin(handle)
                original = self.record.read_bytes()
                self.close(handle)
                if kind == "malformed":
                    self.record.write_bytes(b"future or corrupt schema\n")
                elif kind == "binding":
                    self.record.write_bytes(original.replace(self.key.encode(), b"b" * 64))
                elif kind in ("symlink", "hardlink"):
                    target = self.directory / "foreign"
                    self.record.rename(target)
                    if kind == "symlink":
                        self.record.symlink_to(target)
                    else:
                        os.link(target, self.record)
                else:
                    self.record.chmod(0o644)
                before = self.record.read_bytes()
                self.open(fail=True)
                self.assertEqual(self.record.read_bytes(), before)
                self.record.unlink()
                (self.directory / "foreign").unlink(missing_ok=True)

    def test_changed_record_cannot_be_retired_by_old_owner(self):
        handle = self.open()
        self.begin(handle)
        nonce = self.nonce(handle)
        changed = self.record.read_bytes().replace(nonce, b"00000000-0000-4000-8000-000000000000")
        self.record.write_bytes(changed)
        self.retire(handle, nonce, fail=True)
        self.assertEqual(self.record.read_bytes(), changed)

    def test_lock_symlink_is_rejected(self):
        target = self.directory / "foreign"
        target.write_text("preserve this")
        (self.directory / (self.key + ".lock")).symlink_to(target)
        self.open(fail=True)
        self.assertEqual(target.read_text(), "preserve this")


with tempfile.TemporaryDirectory(prefix="oneplus8-loc-lease-",
                                 dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm")) as build:
    root = Path(build)
    (root / "faults.c").write_text(shim)
    cflags = shlex.split(os.environ.get("GNSS_TEST_CFLAGS", ""))
    libs = shlex.split(os.environ.get("GNSS_TEST_LIBS", ""))
    if not cflags:
        cflags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "gio-2.0"], text=True))
        libs = shlex.split(subprocess.check_output(["pkg-config", "--libs", "gio-2.0"], text=True))
    subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                    "-fsanitize=undefined", "-fno-sanitize-recover=all", *cflags,
                    str(source / "mm-loc-policy-lease.c"), str(root / "faults.c"), *libs,
                    "-Wl,--wrap=fsync", "-Wl,--wrap=renameat2", "-o", str(root / "lease.so")], check=True)
    lib = ctypes.CDLL(str(root / "lease.so"))
    ep = ctypes.POINTER(ctypes.POINTER(Error))
    lib.mm_loc_policy_lease_open.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ep]
    lib.mm_loc_policy_lease_open.restype = ctypes.c_void_p
    lib.mm_loc_policy_device_key.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ep]
    lib.mm_loc_policy_device_key.restype = ctypes.c_void_p
    lib.g_free.argtypes = [ctypes.c_void_p]
    lib.mm_loc_policy_lease_free.argtypes = [ctypes.c_void_p]
    lib.mm_loc_policy_lease_get_nonce.argtypes = [ctypes.c_void_p]
    lib.mm_loc_policy_lease_get_nonce.restype = ctypes.c_char_p
    lib.mm_loc_policy_lease_begin.argtypes = [ctypes.c_void_p, ep]
    lib.mm_loc_policy_lease_retire.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ep]
    lib.g_error_free.argtypes = [ctypes.POINTER(Error)]
    lib.test_events.restype = ctypes.c_char_p
    unittest.main()
