"""Boot-bound, read-only recovery metadata from a private /dev/kmsg reader."""

import re
import os

FAULTS = {
    "Unable to handle kernel ": "memory-fault",
    "Internal error: Oops:": "oops",
    "Kernel panic - not syncing:": "panic",
    "SError Interrupt on CPU": "serror",
    "watchdog: BUG: soft lockup": "soft-lockup",
}


def open_reader(path="/dev/kmsg"):
    descriptor = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_CLOEXEC)
    try:
        os.lseek(descriptor, 0, os.SEEK_END)
    except BaseException:
        os.close(descriptor)
        raise
    return descriptor


def parse_record(raw):
    header, separator, body = raw.partition(b";")
    fields = header.split(b",")
    if (not separator or len(fields) < 4
            or any(not v.isdigit() or len(v) > 20 for v in fields[:3])):
        return None
    sequence, timestamp = map(int, fields[1:3])
    if max(sequence, timestamp) >= 2**64:
        return None
    message = body.split(b"\n", 1)[0].decode("ascii", errors="replace")
    metadata = {"sequence": sequence, "kernel_monotonic_us": timestamp}
    for prefix, kind in FAULTS.items():
        if message.startswith(prefix):
            return {"event": "kernel-fault", **metadata, "kind": kind}
    frame = re.fullmatch(
        r"\s*(?:(pc|lr) : )?([A-Za-z_][A-Za-z0-9_.]{0,127})"
        r"\+0x([0-9a-f]{1,16})/0x([0-9a-f]{1,16})"
        r"(?: \[([A-Za-z0-9_-]{1,64})\])?(?: \(T\))?\s*", message)
    if frame:
        register, function, offset, size, module = frame.groups()
        return {"event": "kernel-frame", **metadata, "register": register or "stack",
                "function": function, "offset": int(offset, 16),
                "size": int(size, 16), "module": module or ""}
    return None
