"""Explicit call route handoff; the hardware adapter owns paired PCM lifetime."""


def headset_profile(profiles):
    # PipeWire assigns the base name to its preferred negotiated codec.
    # Its advertised priority also covers LC3-SWB and vendor LC3 variants;
    # never replace this with an AirPods or mSBC-only whitelist.
    available = [
        name
        for name, profile in profiles.items()
        if (name == "headset-head-unit" or name.startswith("headset-head-unit-"))
        and profile.get("available") in (True, "yes")
        and profile.get("sinks") == profile.get("sources") == 1
    ]
    if not available:
        raise RuntimeError("No available duplex headset profile")
    return max(available, key=lambda name: (profiles[name]["priority"], name))


class Controller:
    def __init__(self, backend, route, muted):
        if route not in ("earpiece", "speaker"):
            raise ValueError("Start from a confirmed phone route")
        self.backend, self.route, self.muted = backend, route, muted
        self.phone_route = route

    def select(self, route):
        if route not in ("earpiece", "speaker", "bluetooth"):
            raise ValueError("Unknown call audio route")
        if route == self.route:
            return
        self.route = "switching"
        try:
            self.backend.transmit(False)
            self.backend.stop_headset()
            if route == "bluetooth":
                self.backend.start_headset(self.muted)
            else:
                self.backend.phone(route, self.muted)
                self.phone_route = route
        except (OSError, RuntimeError):
            self.route = "unavailable"
            raise
        self.route = route

    def set_muted(self, muted):
        if self.route not in ("earpiece", "speaker", "bluetooth"):
            raise RuntimeError("Call route is unavailable")
        self.muted = muted
        try:
            self.backend.transmit(not muted)
        except (OSError, RuntimeError):
            self.route = "unavailable"
            raise

    def fallback(self):
        self.select(self.phone_route)
