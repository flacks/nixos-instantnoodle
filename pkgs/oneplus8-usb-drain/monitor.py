"""Report sustained net discharge on a USB sink. Never control the charger."""

import re
import subprocess
import time
from collections import deque
from pathlib import Path

INTERVAL = 60
SAMPLES = 6
DRAIN_UA = -25000
MEAN_UA = -50000
NOTIFICATIONS = "org.freedesktop.Notifications"
PATH = "/org/freedesktop/Notifications"
SAFETY = r"^qcom-smbx-charger [^ ]+: battery safety (cutoff:|recovered;)"


def sample(root=Path("/sys/class")):
    """None means no sink, even when supplying power to a USB accessory."""
    port = root / "typec"
    # The PMIC's own protection disables ONLINE. The Type-C partner and
    # power role are independent of that bit. Never use the data role here.
    if not (port / "port0-partner").is_dir():
        return None
    if "[sink]" not in (port / "port0/power_role").read_text().split():
        return None

    battery = root / "power_supply/bq27411-0"
    percent = int((battery / "capacity").read_text())
    target = int((battery / "charge_control_end_threshold").read_text())
    if not 0 <= percent <= 100 or not 1 <= target <= 100:
        raise ValueError("invalid battery reading")
    # Lowering the target deliberately discharges the pack down to it.
    if percent > target:
        return None
    current = int((battery / "current_now").read_text())
    online = int((root / "power_supply/pm8150b-charger/online").read_text())
    return current, online


class Window:
    def __init__(self):
        self.readings = deque(maxlen=SAMPLES)
        self.last = None
        self.active = False

    def update(self, now, reading):
        if reading is None:
            self.readings.clear()
            self.active = False
            return False
        if self.last is not None and not INTERVAL <= now - self.last <= 1.5 * INTERVAL:
            self.readings.clear()
        self.last = now
        current, _ = reading
        self.readings.append(current)
        if self.active:
            # A brief recovery under a varying load must not cause alert loops.
            if len(self.readings) >= 3 and min(list(self.readings)[-3:]) >= DRAIN_UA:
                self.active = False
                self.readings.clear()
        elif len(self.readings) == SAMPLES:
            # Require discharge at the start and both final readings. Allow
            # one brief interruption in the middle of the five-minute span.
            self.active = (
                self.readings[0] < DRAIN_UA
                and self.readings[-2] < DRAIN_UA
                and current < DRAIN_UA
                and sum(v < DRAIN_UA for v in self.readings) >= SAMPLES - 1
                and sum(self.readings) <= MEAN_UA * SAMPLES
            )
        return self.active


def run(*cmd):
    return subprocess.check_output(cmd, text=True, timeout=5, stderr=subprocess.DEVNULL).strip()


def explanation(online):
    if online:
        return "USB power isn't keeping up. Reduce the load or use a suitable wall charger."
    # Only query charger events, once per warning. Recovery supersedes a
    # previous cutoff. A user without kernel journal access gets the fallback.
    try:
        event = run(
            "journalctl",
            "-k",
            "-b",
            "-q",
            "-n1",
            "--no-pager",
            "-o",
            "cat",
            "--case-sensitive=yes",
            "--grep=" + SAFETY,
        )
    except (OSError, subprocess.SubprocessError):
        event = ""
    match = re.fullmatch(SAFETY + r" stage=.+ reason=(-?\d+) control-result=0", event)
    if match and match[1] == "cutoff:":
        cause = {"-75": "voltage limit", "-27": "current limit", "-110": "timeout"}.get(
            match[2], "safety check"
        )
        return f"USB input stopped after a {cause}. Disconnect the cable and check the phone."
    return "USB input is off. Check the phone and power source."


def call(destination, path, interface, method, *args):
    return run(
        "busctl", "--user", "--timeout=3s", "call", destination, path, interface, method, *args
    ).split()


def notify(title, message, *, silent=False):
    # Bind the ID to the actual notification daemon, including on restart.
    name = "org.freedesktop.DBus"
    _, owner = call(name, "/org/freedesktop/DBus", name, "GetNameOwner", "s", NOTIFICATIONS)
    owner = owner.strip('"')
    # Phosh treats even a false suppress-sound hint as a quiet profile.
    hints = ["1", "urgency", "y", "2"]
    if silent:
        hints = ["2", "urgency", "y", "1", "x-phosh-fb-profile", "s", "none"]
    _, number = call(
        owner,
        PATH,
        NOTIFICATIONS,
        "Notify",
        "susssasa{sv}i",
        "Battery",
        "0",
        "battery-caution-symbolic",
        title,
        message,
        "0",
        *hints,
        "10000" if silent else "0",
    )
    return owner, number


def close(owner, number):
    call(owner, PATH, NOTIFICATIONS, "CloseNotification", "u", number)


def main():
    window = Window()
    notice = None
    while True:
        try:
            reading = sample()
        except (ValueError, OSError):
            # No new warning from incomplete data. Keep any existing warning.
            window.readings.clear()
        else:
            active = window.update(time.clock_gettime(time.CLOCK_BOOTTIME), reading)
            try:
                if active and notice is None:
                    notice = notify("Battery draining while plugged in", explanation(reading[1]))
                elif not active and notice is not None:
                    old, notice = notice, None
                    close(*old)
            except (OSError, ValueError, subprocess.SubprocessError):
                print("Battery notification service unavailable", flush=True)
        # Ordinary sleep does not request an alarm to wake a suspended phone.
        time.sleep(INTERVAL)


if __name__ == "__main__":
    main()
