"""Set the panel once before Phosh starts, using its slider's brightness curve."""
import math
from pathlib import Path
import sys

compatible = Path("/proc/device-tree/compatible").read_bytes().split(b"\0")
if b"qcom,sm8250" not in compatible or not {
    b"oneplus,instantnoodle", b"oneplus,instantnoodlet"
}.intersection(compatible):
    raise SystemExit("This brightness policy requires a OnePlus 8")

percent = int(sys.argv[1])
if not 1 <= percent <= 100:
    raise SystemExit("Brightness percentage must be between 1 and 100")
panel = Path("/sys/class/backlight/ae94000.dsi.0")
maximum = int((panel / "max_brightness").read_text())
minimum = max(1, maximum // 100)
if maximum <= minimum:
    raise SystemExit("Invalid panel brightness range")
scale = (panel / "scale").read_text().strip()
# Phosh 0.54 backlight.c/backlight-sysfs.c: unknown and linear hardware
# scales use a logarithmic slider; non-linear hardware uses raw interpolation.
if scale in ("unknown", "linear"):
    value = math.exp(math.log(minimum) + math.log(maximum / minimum) * percent / 100)
elif scale == "non-linear":
    value = minimum + (maximum - minimum) * percent / 100
else:
    raise SystemExit(f"Unsupported panel brightness scale: {scale}")
level = min(maximum, max(minimum, math.floor(value + 0.5)))
(panel / "brightness").write_text(f"{level}\n")
if int((panel / "brightness").read_text()) != level:
    raise SystemExit("Panel brightness readback did not match")
print(f"Boot brightness: {percent}% in Phosh ({level}/{maximum} panel units)")
