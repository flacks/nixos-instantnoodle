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
    pmic = re.fullmatch(
        r"instantnoodle-sdx55-lifecycle sdx55-lifecycle: retained PMIC reset "
        r"source=([0-9]{1,20}) target=([0-9]{1,20}) result=(-?[0-9]{1,10})", message)
    if pmic:
        source, target, result = map(int, pmic.groups())
        if max(source, target) >= 2**64 or not -(2**31) <= result < 2**31:
            return None
        return {"event": "pmic-reset", **metadata, "source_generation": source,
                "target_generation": target, "result": result}
    liveness = re.fullmatch(
        r"mhi-pci-generic 0002:01:00\.0: PCI liveness check: "
        r"generation=([0-9]{1,20}) config_read=([01]) config_result=(-?[0-9]{1,10}) "
        r"vendor=(0x[0-9a-f]{1,4}|0) ee=([0-9]{1,10}) pm=(0x[0-9a-f]{1,8}|0) "
        r"blocked=([01]) initializing=([01])", message)
    if liveness:
        generation, read, result, vendor, ee, pm, blocked, initializing = liveness.groups()
        generation, result, ee = int(generation), int(result), int(ee)
        if generation >= 2**64 or not -(2**31) <= result < 2**31 or ee >= 2**32:
            return None
        return {"event": "pci-liveness", **metadata, "generation": generation,
                "config_read": read == "1", "config_result": result,
                "vendor": int(vendor, 16), "ee": ee, "pm": int(pm, 16),
                "blocked": blocked == "1", "initializing": initializing == "1"}
    link = re.fullmatch(
        r"qcom-pcie 1c10000\.pcie: link check: PCIe capability=(0x[0-9a-f]{1,4}|0) "
        r"LNKSTA=(0x[0-9a-f]{1,4}|0)", message)
    if link:
        return {"event": "pcie-link", **metadata,
                "capability": int(link[1], 16), "link_status": int(link[2], 16)}
    if message == "mhi-pci-generic 0002:01:00.0: Device died":
        return {"event": "pci-health-failure", **metadata}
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
