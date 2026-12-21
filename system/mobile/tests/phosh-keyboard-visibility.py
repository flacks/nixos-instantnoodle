"""Only run in the Nix check's isolated, headless Phoc with empty entries."""

import os
from pathlib import Path
import subprocess
import time


scenario = os.environ["ROTATION"]
rotation = "normal" if scenario == "rotate" else scenario
adapter = Path(os.environ["ADAPTER"])
bus = ["sm.puri.OSK0", "/sm/puri/OSK0", "sm.puri.OSK0"]


def wait_for_keyboard(label, expected, orientation=rotation):
    # The adapter reports requested visibility even when wvkbd is stuck.
    # Require a textured lower screen (keys) or a plain one (no keyboard).
    # Allow the old surface and any pending lock animation to settle.
    time.sleep(0.35)
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline:
        time.sleep(0.08)
        state = subprocess.run(["busctl", "--user", "get-property", *bus, "Visible"],
                               capture_output=True, timeout=2)
        if state.stdout.strip() != (b"b true" if expected else b"b false"):
            continue
        frame = subprocess.check_output(["grim", "-t", "ppm", "-"], timeout=2)
        fmt, size, depth, pixels = frame.split(b"\n", 3)
        width, height = map(int, size.split())
        assert fmt == b"P6" and depth == b"255" and len(pixels) == 3 * width * height
        assert (width > height) == (orientation != "normal")
        strip = pixels[-width * 3 * 170:-width * 3 * 30:3]
        if (len(set(strip)) > 32) == expected:
            return
    raise AssertionError(f"{orientation} {label} did not render expected visibility {expected}")


assert os.environ["WLR_BACKENDS"] == "headless" and os.environ["WAYLAND_DISPLAY"] == "test-visibility"
subprocess.run(["wlr-randr", "--output", "HEADLESS-1", "--custom-mode", "1080x2400",
                "--scale", "2", "--transform", rotation], check=True)
with subprocess.Popen([adapter / "bin/phosh-wvkbd-adapter", "--keyboard", os.environ["KEYBOARD"],
                       "--input-method-monitor", adapter / "libexec/phosh-wvkbd-input-method-monitor",
                       "--", "-H", "320", "-L", "180"]) as service:
    try:
        wait_for_keyboard("startup", False)
        if scenario != "rotate":
            with subprocess.Popen(["./client"], stdin=subprocess.PIPE) as client:
                try:
                    wait_for_keyboard("app", True)
                    time.sleep(0.4)
                    for stage, visible in [("lock", False), ("open", True),
                                           ("dismiss", False), ("reopen", True)]:
                        client.stdin.write(b"+")
                        client.stdin.flush()
                        wait_for_keyboard(stage, visible)
                finally:
                    client.stdin.close()
                assert client.wait(timeout=3) == 0
            wait_for_keyboard("exit", False)
        for visible in (True, False):
            subprocess.run(["busctl", "--user", "call", *bus, "SetVisible", "b",
                            str(visible).lower()], check=True, timeout=2)
            wait_for_keyboard("manual", visible)
            if visible and scenario == "rotate":
                for transform in ("90", "270", "normal"):
                    subprocess.run(["wlr-randr", "--output", "HEADLESS-1",
                                    "--transform", transform], check=True, timeout=3)
                    wait_for_keyboard("rotate", True, transform)
                # Phoc warns after three seconds if any layer never committed its ack.
                time.sleep(3.2)
    finally:
        service.terminate()
        try:
            service.wait(timeout=3)
        except subprocess.TimeoutExpired:
            service.kill()
            raise
    assert service.returncode == 0
Path(f"passed-{scenario}").touch()
