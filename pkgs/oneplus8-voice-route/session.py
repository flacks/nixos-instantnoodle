"""Serialize one CallAudio owner's requests against one real modem call."""

import re

FIELDS = {
    "bind": {"call"},
    "quiesce": set(),
    "prepare": {"source", "sink"},
    "mute": {"muted"},
    "restore": set(),
    "release": set(),
}


class Session:
    def __init__(self, backend):
        self.backend = backend
        self.serial = 0
        self.phase = "unbound"
        self.closed = False

    def request(self, request):
        if not isinstance(request, dict):
            raise TypeError("Invalid request")
        operation = request.get("operation")
        serial = request.get("serial")
        if (
            self.closed
            or not isinstance(operation, str)
            or operation not in FIELDS
            or set(request) != {"serial", "operation"} | FIELDS[operation]
            or type(serial) is not int
            or not self.serial < serial < 2**64
        ):
            raise RuntimeError("Invalid or stale request")
        if operation == "bind":
            if (
                self.phase != "unbound"
                or not isinstance(request["call"], str)
                or not re.fullmatch(
                    r"/org/freedesktop/ModemManager1/Call/[0-9]+", request["call"]
                )
            ):
                raise RuntimeError("Invalid call binding")
            self.backend.bind(request["call"])
            self.phase = "phone"
        else:
            if self.phase == "unbound":
                raise RuntimeError("Bind an active modem call first")
            if operation != "release":
                self.backend.check()
            if operation == "quiesce":
                self.backend.quiesce()
                self.phase = "quiesced"
            elif operation == "prepare":
                if self.phase != "quiesced" or not all(
                    isinstance(request[name], str)
                    and re.fullmatch(r"[1-9][0-9]{0,19}", request[name])
                    for name in ("source", "sink")
                ):
                    raise RuntimeError(
                        "Drain the preceding route before preparing a headset"
                    )
                self.backend.prepare(request["source"], request["sink"])
                self.phase = "headset"
            elif operation == "mute":
                if type(request["muted"]) is not bool or self.phase not in (
                    "phone",
                    "headset",
                ):
                    raise RuntimeError(
                        "Prepare a route before applying microphone state"
                    )
                self.backend.mute(request["muted"], self.phase == "headset")
            elif operation == "restore":
                if self.phase != "quiesced":
                    raise RuntimeError(
                        "Drain the headset before restoring native controls"
                    )
                self.backend.restore()
                self.phase = "phone"
            elif operation == "release":
                self.close()
        self.serial = serial
        return {"serial": serial, "success": True, "phase": self.phase}

    def check(self):
        if self.phase != "unbound" and not self.closed:
            self.backend.check()

    def close(self):
        if not self.closed:
            if self.phase != "unbound":
                self.backend.cleanup()
            self.closed = True
            self.phase = "closed"
