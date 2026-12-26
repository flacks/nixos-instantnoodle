"""Check the actual GtkBuilder destinations after applying the phone patches."""

import sys
from pathlib import Path
from xml.etree import ElementTree

# Mobile Settings on the phone owns shell preferences only. GNOME Settings
# expects an empty variant array unless the panel takes a specific subpage.
GNOME = "panel.launch-panel"
MOBILE = "panel.launch-mobile-panel"
EXPECTED = {
    "wwaninfo": (GNOME, '("wwan", @av [])'),
    "wifiinfo": (GNOME, '("wifi", @av [])'),
    "btinfo": (GNOME, '("bluetooth", @av [])'),
    "batteryinfo": (GNOME, '("power", @av [])'),
    "feedbackinfo": (MOBILE, '("feedback", [<"">])'),
    "torchinfo": (GNOME, '("power", @av [])'),
    "dockedinfo": (GNOME, '("display", @av [])'),
    "vpninfo": (GNOME, '("network", @av [])'),
    "src/ui/audio-settings.ui": (GNOME, '("sound", @av [])'),
    "src/ui/brightness-settings.ui": (GNOME, '("power", @av [])'),
    "src/ui/bt-status-page.ui": (GNOME, '("bluetooth", @av [])'),
    "src/ui/wifi-status-page.ui": (GNOME, '("wifi", @av [])'),
    "src/ui/feedback-status-page.ui": (MOBILE, '("feedback", [<"">])'),
    "src/ui/top-panel.ui": (MOBILE, '("topbar", [<"">])'),
    "plugins/location-quick-setting/qs.ui": (GNOME, '("privacy", [<"location">])'),
    "plugins/scaling-quick-setting/qs.ui": (GNOME, '("display", @av [])'),
    "plugins/wifi-hotspot-quick-setting/status-page.ui": (GNOME, '("wifi", @av [])'),
    "plugins/caffeine-quick-setting/qs.ui": (MOBILE, '("topbar", [<"caffeine-quick-setting">])'),
}


def destinations(root):
    for pattern in ("src/ui/*.ui", "plugins/*-quick-setting/*.ui"):
        for path in sorted(root.glob(pattern)):
            for widget in ElementTree.parse(path).iter():
                props = {p.get("name"): p.text for p in widget.findall("property")}
                for prefix in ("action-", "long-press-action-"):
                    action = props.get(prefix + "name")
                    if action in (GNOME, MOBILE):
                        name = path.relative_to(root).as_posix()
                        if name == "src/ui/quick-settings.ui":
                            if prefix != "long-press-action-":
                                raise ValueError("Normal tile presses must not launch Settings")
                            name = props["status-icon"]
                        yield name, (action, props[prefix + "target"])


if __name__ == "__main__":
    actual = list(destinations(Path(sys.argv[1])))
    if sorted(actual) != sorted(EXPECTED.items()):
        for key, value in sorted(set(actual) ^ set(EXPECTED.items())):
            print(key, value, file=sys.stderr)
        sys.exit("Unexpected Phosh settings destinations")
    print(f"Verified {len(actual)} Phosh settings destinations")
