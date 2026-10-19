"""Use the pinned Phosh plugin build/registration scaffolding."""

from pathlib import Path

old = "simple-custom-quick-setting"
new = "power-profile-quick-setting"
source = Path("plugins") / old
target = Path("plugins") / new
target.mkdir()
for name in (
    "meson.build",
    f"phosh-plugin-{old}.c",
    f"phosh-plugin-{old}.gresources.xml",
    f"{old}.desktop.in.in",
):
    text = (source / name).read_text()
    for before, after in (
        (old, new),
        ("simple_custom", "power_profile"),
        ("SIMPLE_CUSTOM", "POWER_PROFILE"),
        ("Simple Custom", "Power Mode"),
        ("Simple custom", "Power mode"),
    ):
        text = text.replace(before, after)
    text = "\n".join(
        line for line in text.splitlines()
        if not line.startswith(("X-Phosh-PluginHidden", "NoDisplay="))
    ) + "\n"
    if name.endswith(".desktop.in.in"):
        text = text.replace(
            "Comment=A simple custom quick setting for demonstration purposes.",
            "Comment=Choose a power profile",
        )
    (target / name.replace(old, new)).write_text(text)
meson = Path("plugins/meson.build")
text = meson.read_text()
needle = f"  '{old}',"
assert text.count(needle) == 1
meson.write_text(text.replace(needle, needle + f"\n  '{new}',"))
