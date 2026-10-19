#!/usr/bin/env python3
"""Exercise the live portal/RTKit boundary without playing or recording audio."""
import ctypes as C
import json
import os
import resource


class BusError(C.Structure):
    _fields_ = [("name", C.c_char_p), ("message", C.c_char_p), ("need_free", C.c_int)]


# Use this process's own bus connection: the portal must reject a busctl child
# asking to promote its parent, which is outside the child's application identity.
lib = C.CDLL("/run/current-system/systemd/lib/libsystemd.so.0")
lib.sd_bus_open_user.argtypes = [C.POINTER(C.c_void_p)]
lib.sd_bus_open_user.restype = C.c_int
lib.sd_bus_set_method_call_timeout.argtypes = [C.c_void_p, C.c_uint64]
lib.sd_bus_set_method_call_timeout.restype = C.c_int
lib.sd_bus_call_method.argtypes = [
    C.c_void_p, C.c_char_p, C.c_char_p, C.c_char_p, C.c_char_p,
    C.POINTER(BusError), C.POINTER(C.c_void_p), C.c_char_p,
]
lib.sd_bus_call_method.restype = C.c_int
lib.sd_bus_error_free.argtypes = [C.POINTER(BusError)]
lib.sd_bus_error_free.restype = C.c_void_p
lib.sd_bus_message_unref.argtypes = [C.c_void_p]
lib.sd_bus_message_unref.restype = C.c_void_p
lib.sd_bus_unref.argtypes = [C.c_void_p]
lib.sd_bus_unref.restype = C.c_void_p

bus = C.c_void_p()
reply = C.c_void_p()
error = BusError()

old_policy = os.sched_getscheduler(0)
old_params = os.sched_getparam(0)
# RealtimeKit requires a bounded runaway-CPU limit. This process only makes
# one request, checks its own policy, and immediately restores that policy.
resource.setrlimit(resource.RLIMIT_RTTIME, (200_000, 200_000))
# RTKit also requires reset-on-fork, as PipeWire's RT module sets itself.
reset = os.SCHED_RESET_ON_FORK
os.sched_setscheduler(0, old_policy | reset, old_params)
try:
    result = lib.sd_bus_open_user(C.byref(bus))
    if result < 0:
        raise OSError(-result, os.strerror(-result))
    result = lib.sd_bus_set_method_call_timeout(bus, 10_000_000)
    if result < 0:
        raise OSError(-result, os.strerror(-result))
    result = lib.sd_bus_call_method(
        bus,
        b"org.freedesktop.portal.Desktop",
        b"/org/freedesktop/portal/desktop",
        b"org.freedesktop.portal.Realtime",
        b"MakeThreadRealtimeWithPID",
        C.byref(error), C.byref(reply), b"ttu",
        C.c_uint64(os.getpid()), C.c_uint64(os.getpid()), C.c_uint32(1),
    )
    passed = (
        result >= 0
        and os.sched_getscheduler(0) == (os.SCHED_RR | reset)
        and os.sched_getparam(0).sched_priority == 1
    )
    detail = (error.message or b"").decode(errors="replace")
    print(json.dumps({"portal_realtime": passed, "error": detail}))
    raise SystemExit(0 if passed else 1)
finally:
    # An unprivileged process cannot clear reset-on-fork again. Retain the flag
    # while restoring its non-RT policy, then exit without spawning anything.
    os.sched_setscheduler(0, old_policy | reset, old_params)
    lib.sd_bus_message_unref(reply)
    lib.sd_bus_error_free(C.byref(error))
    lib.sd_bus_unref(bus)
