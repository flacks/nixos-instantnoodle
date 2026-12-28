# SPDX-License-Identifier: MIT
"""Host-only NCI 2.x startup and optional reset with simulated IRQ timestamps.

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
def require_ready(sample, *, pending_allowed=False):
    # A pending notification can hold IRQ high immediately after the
    # reset response. That does not relax any other requirement.
    irq = sample.get("irq_asserted")
    if (
        len(sample) != 6
        or type(irq) is not bool
        or (irq and not pending_allowed)
        or sample.get("l12a_held") is not True
        or sample.get("firmware_mode") is not False
        or sample.get("shared_owner") is not False
        or sample.get("power_ready") is not True
        or sample.get("clock_ready") is not True
    ):
        raise ValueError("Controller readiness and exclusive use must be confirmed")


class Startup:
    def __init__(self):
        self.state = "new"
        self.deadline = None
        self.last = None
        self.identity = None

    def close(self):
        # Discard the handoff. Software teardown never permits a new attempt.
        self.state = "closed"
        self.deadline = None
        self.last = None
        self.identity = None

    def start(self, now, **sample):
        if self.state != "new":
            raise ValueError("Startup attempt already used")
        try:
            require_ready(sample)
            if type(now) is not int or now < 0:
                raise ValueError("Invalid startup time")
        except ValueError:
            self.close()
            raise
        self.state = "response"
        self.last = now
        self.deadline = now + MAX_WAIT_MS
        return KEEP

    def finish(self, now, **sample):
        """Propose one KEEP reset only after successful INIT on this handoff."""
        if self.state != "complete":
            raise ValueError("No initialized session")
        try:
            require_ready(sample)
            if type(now) is not int or now < self.last:
                raise ValueError("Invalid finish time")
        except ValueError:
            self.close()
            raise
        self.state = "finish_response"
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
            finishing = self.state in ("finish_response", "finish_notification")
            if (
                self.state in ("response", "finish_response")
                and header == b"\x40\x00"
                and data == b"\x00"
            ):
                require_ready(after, pending_allowed=True)
                self.state = "finish_notification" if finishing else "notification"
                return None
            if (
                self.state in ("notification", "finish_notification")
                and header == b"\x60\x00"
            ):
                # Only a reply to our reset with configuration retained.
                if (
                    len(data) not in (9, 10)
                    or data[:2] != b"\x02\x00"
                    or data[2] >> 4 != 2
                    or data[3] != 0x04
                    or data[4] != len(data) - 5
                    or data[-4] not in (0xA3, 0xA4)
                    or data[-3] != 0x01
                ):
                    raise ValueError("Unconfirmed configuration or SN100 identity")
                require_ready(after)
                if finishing:
                    if data != self.identity:
                        raise ValueError("Controller identity changed")
                    self.state = "reset_confirmed"
                    self.deadline = None
                    return None
                self.identity = data
                self.state = "init"
                self.deadline = now + MAX_WAIT_MS
                return INIT
            if self.state == "init" and header == b"\x40\x01":
                check_interfaces(data)
                require_ready(after)
                self.state = "complete"
                self.deadline = None
                return None
            raise ValueError("Unexpected frame or state")
        except ValueError:
            self.close()
            raise
