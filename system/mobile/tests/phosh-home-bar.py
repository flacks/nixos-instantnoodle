"""Exercise the real home bar inside the check's isolated X11-backed Phoc."""

import os
from pathlib import Path
import subprocess
import time

assert os.environ["WAYLAND_DISPLAY"] == "test-bar" and os.environ["WLR_BACKENDS"] == "x11"
os.environ["DISPLAY"] = os.environ["TEST_DISPLAY"]
bus = ["sm.puri.OSK0", "/sm/puri/OSK0", "sm.puri.OSK0"]
output = ["wlr-randr", "--output", "X11-1"]
adapter = Path(os.environ["ADAPTER"])


def wait_for_bar(rotation, visible):
    # At 2x the pill is centered 15 physical pixels from the portrait edge
    # and 39 from either landscape edge. Check it above both app and OSK.
    portrait = rotation == "normal"
    offset = 15 if portrait else 39
    deadline = time.monotonic() + 4
    while time.monotonic() < deadline:
        time.sleep(0.12)
        state = subprocess.run(["busctl", "--user", "get-property", *bus, "Visible"],
                               capture_output=True, timeout=2)
        if state.stdout.strip() != (b"b true" if visible else b"b false"):
            continue
        frame = subprocess.check_output(["grim", "-t", "ppm", "-"], timeout=2)
        fmt, size, depth, pixels = frame.split(b"\n", 3)
        width, height = map(int, size.split())
        assert fmt == b"P6" and depth == b"255"
        if (width, height) != ((1080, 2400) if portrait else (2400, 1080)):
            continue
        start = 3 * ((height - offset) * width + width // 2)
        if pixels[start] <= 130 or pixels[start + 600] >= 115:
            continue
        if (len(set(pixels[-width * 3 * 220:-width * 3 * 85:3])) > 32) == visible:
            return
    raise AssertionError(f"rotation {rotation}, expected bar at {offset}px, keyboard {visible}")


subprocess.run([*output, "--custom-mode", "1080x2400", "--scale", "2"], check=True)
processes = []
try:
    processes.append(subprocess.Popen([
        adapter / "bin/phosh-wvkbd-adapter", "--keyboard", os.environ["KEYBOARD"],
        "--input-method-monitor", adapter / "libexec/phosh-wvkbd-input-method-monitor",
        "--", "-H", "320", "-L", "180"]))
    processes.append(subprocess.Popen([os.environ["PHOSH"], "-U"]))
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        result = subprocess.run(["busctl", "--user", "get-property", "org.gnome.Shell",
                                 "/org/gnome/Shell", "org.gnome.Shell", "ShellVersion"],
                                capture_output=True, timeout=2)
        if result.returncode == 0:
            break
        time.sleep(0.12)
    else:
        raise AssertionError("Phosh did not start")
    processes.append(subprocess.Popen(["./app"]))
    wait_for_bar("normal", False)
    subprocess.run(["busctl", "--user", "call", *bus, "SetVisible", "b", "true"], check=True)
    for rotation, x, y in [("normal", 540, 2386), ("90", 1040, 1200),
                            ("270", 40, 1200), ("normal", 540, 2386)]:
        subprocess.run([*output, "--transform", rotation], check=True)
        time.sleep(0.8)
        wait_for_bar(rotation, True)
        for visible in (False, True):
            subprocess.run(["xdotool", "mousemove", str(x), str(y), "sleep", "0.1",
                            "mousedown", "1", "sleep", "0.75", "mouseup", "1"], check=True)
            wait_for_bar(rotation, visible)
    # Pass through portrait just long enough to start folding. The keyboard
    # and the bar must both remain visible after the final configure.
    for rotation in ("90", "270", "90", "270", "normal"):
        subprocess.run([*output, "--transform", "normal"], check=True)
        time.sleep(0.09)
        subprocess.run([*output, "--transform", rotation], check=True)
        time.sleep(0.8)
        wait_for_bar(rotation, True)
    assert all(p.poll() is None for p in processes)
    Path("passed").touch()
finally:
    for p in reversed(processes):
        p.terminate()
        try:
            p.wait(timeout=2)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
