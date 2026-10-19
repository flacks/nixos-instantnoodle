"""Display-only wake policy, independent of device and D-Bus transports."""

from dataclasses import dataclass


@dataclass
class Policy:
    mode: int = 0
    pocket: bool = True
    blank: bool = False
    claimed: bool = False
    near: bool | None = None
    uncovered_since: float | None = None
    last_wake: float = float("-inf")
    first_tap: float | None = None

    @property
    def wants_sensor(self):
        return self.blank and self.mode != 0 and self.pocket

    @property
    def driver_mode(self):
        # This panel reliably reports single taps, but not firmware double taps.
        # Keep both settings in low-power gesture mode and count pairs here.
        return 1 if self.blank and self.mode else 0

    def reset_taps(self):
        self.first_tap = None

    def sensor(self, claimed, near, now):
        if not claimed or near is None:
            self.reset_taps()
            self.claimed = False
            self.near = None
            self.uncovered_since = None
            return
        if not self.claimed or self.near != near:
            self.reset_taps()
            self.uncovered_since = now if not near else None
        self.claimed = True
        self.near = near

    def tap(self, gesture, now):
        if not self.blank or not self.mode or gesture not in (1, self.mode):
            self.reset_taps()
            return False
        if now - self.last_wake < 1.0:
            self.reset_taps()
            return False
        if self.pocket and (
            not self.claimed
            or self.near is not False
            or self.uncovered_since is None
            or now - self.uncovered_since < 0.25
        ):
            self.reset_taps()
            return False
        if self.mode == 2 and gesture == 1:
            if self.first_tap is None or now - self.first_tap > 0.5:
                self.first_tap = now
                return False
            if now - self.first_tap < 0.06:
                return False
        self.reset_taps()
        self.last_wake = now
        return True
