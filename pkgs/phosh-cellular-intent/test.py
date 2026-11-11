"""Compile actual Phosh Cellular handlers with synthetic NM/UI peers."""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


def function(source, name):
    match = re.search(r"(?m)^(?:static )?(?:void|gboolean)\n" + re.escape(name) + r"\s*\([^;{}]*\)\n\{", source)
    if match is None:
        raise AssertionError("Missing real Phosh function: " + name)
    return source[match.start():source.index("\n}", match.end()) + 2]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--caller-only", action="store_true")
    args = parser.parse_args()
    src = args.source / "src"
    caller = (src / "quick-settings.c").read_text()
    template = Path(__file__).with_suffix(".c").read_text()
    getters = notify = ""
    if not args.caller_only:
        manager = (src / "wwan/wwan-manager.c").read_text()
        getters = "#define TEST_RADIO_API 1\n" + "\n".join(function(manager, n) for n in (
            "phosh_wwan_manager_get_radio_available", "phosh_wwan_manager_get_radio_enabled"))
        notify = function(manager, "on_radio_intent_changed")
        ready = function(manager, "on_nm_client_ready")
        for name in ("notify::wwan-enabled", "notify::nm-running", "on_radio_intent_changed"):
            assert name in ready, "NM lifecycle notification is not wired: " + name
        info = (src / "wwan-info.c").read_text()
        update = function(info, "update_icon_data")
        for name in ("get_radio_available", "get_radio_enabled"):
            assert name in update, "WWanInfo has another state owner: " + name
        for name in ("notify::radio-available", "notify::radio-enabled"):
            assert name in info, "WWanInfo does not follow NM intent changes: " + name
    text = template.replace("/* RADIO GETTERS */", getters).replace("/* RADIO NOTIFY */", notify)
    text = text.replace("/* ACTUAL CLICK HANDLER */", function(caller, "on_wwan_clicked"))
    with tempfile.TemporaryDirectory(prefix="phosh-radio-", dir=os.environ.get("NIX_BUILD_TOP")) as work:
        c = Path(work) / "test.c"
        c.write_text(text)
        exe = c.with_suffix("")
        cc = shlex.split(os.environ.get("HOST_CC", os.environ.get("CC", "cc")))
        subprocess.run(cc + ["-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
            "-Wno-unused-parameter", "-Wno-unused-variable", str(c), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=10)


if __name__ == "__main__":
    main()
