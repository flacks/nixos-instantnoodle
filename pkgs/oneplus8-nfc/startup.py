# SPDX-License-Identifier: MIT
"""Host-only model of one NCI 2.x startup using simulated IRQ timestamps.

No device access. A returned command is a proposed transcript entry. No
command is produced by close, failure, or expiry. Time is in milliseconds.
"""

KEEP = bytes.fromhex("20 00 01 00")  # CORE_RESET_CMD, KEEP_CONFIG
INIT = bytes.fromhex("20 01 02 00 00")  # CORE_INIT_CMD, optional features off
MAX_WAIT_MS = 5000  # Linux NCI_RESET_TIMEOUT and NCI_INIT_TIMEOUT


def decode(frame):
    if type(frame) is not bytes or len(frame) < 3 or len(frame) != 3 + frame[2]:
        raise ValueError("Invalid frame length")
    return frame[:2], frame[3:]


def check_interfaces(data):
    # nci_core_init_rsp_nci_ver2, then pairs of type and extension count.
    if len(data) < 14 or data[0] != 0 or not data[13]:
        raise ValueError("Unsuccessful or incomplete initialization")
    pos = 14
    for _ in range(data[13]):
        if len(data) - pos < 2:
            raise ValueError("Missing RF interface")
        pos += 2 + data[pos + 1]
    if pos != len(data):
        raise ValueError("Inconsistent RF interface list")


# Treat a missing reading, an extra field or an integer as unknown.
# An unclaimed high enable input cannot establish power or ownership.
def require_idle(sample):
    if (
        len(sample) != 5
        or sample.get("irq_asserted") is not False
        or sample.get("firmware_mode") is not False
        or sample.get("shared_owner") is not False
        or sample.get("power_ready") is not True
        or sample.get("clock_ready") is not True
    ):
        raise ValueError("Controller readiness and exclusive use must be confirmed")


class Startup:
    def __init__(self):
        self.close()

    def close(self):
        self.state = "closed"
        self.deadline = None
        self.last = None

    def start(self, now, **sample):
        if self.state != "closed":
            raise ValueError("Startup already in progress")
        require_idle(sample)
        if type(now) is not int or now < 0:
            raise ValueError("Invalid startup time")
        self.state = "response"
        self.last = now
        self.deadline = now + MAX_WAIT_MS
        return KEEP

    def expire(self, now):
        if self.deadline is None:
            return False
        if type(now) is not int or now < self.last:
            self.close()
            raise ValueError("Invalid clock")
        if now >= self.deadline:
            self.close()
            return True
        self.last = now
        return False

    def receive(self, now, frame, **after):
        if self.expire(now):
            raise TimeoutError("NCI deadline expired")
        try:
            header, data = decode(frame)
            if self.state == "response" and header == b"\x40\x00" and data == b"\x00":
                self.state = "notification"
                return None
            if self.state == "notification" and header == b"\x60\x00":
                # Only a reply to our reset with configuration retained.
                if (
                    len(data) < 5
                    or data[:2] != b"\x02\x00"
                    or data[2] >> 4 != 2
                    or data[4] != len(data) - 5
                ):
                    raise ValueError("Unconfirmed configuration or version")
                require_idle(after)
                self.state = "init"
                self.deadline = now + MAX_WAIT_MS
                return INIT
            if self.state == "init" and header == b"\x40\x01":
                check_interfaces(data)
                require_idle(after)
                self.state = "complete"
                self.deadline = None
                return None
            raise ValueError("Unexpected frame or state")
        except ValueError:
            self.close()
            raise
