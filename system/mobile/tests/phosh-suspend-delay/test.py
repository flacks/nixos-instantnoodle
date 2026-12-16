#!/usr/bin/env python3
"""Run the built screen saver callbacks against a private logind fixture."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

FIXTURE = Path(__file__).with_name("fixture.c")
CASES = ("dark", "visible", "delayed-blank", "delayed-dispose",
         "dark-unlocked", "inflight", "error-then-recover")


def extract(source, out):
    def function(name):
        sig = re.search(r"\nstatic [^;\n]*\n" + name + r" \(", source)
        if not sig:
            raise ValueError("Missing source callback " + name)
        return source[sig.start() + 1:source.index("\n}", sig.end()) + 2]

    struct = re.search(r"typedef struct _PhoshScreenSaverManager\s*\{.*?\} PhoshScreenSaverManager;",
                       source, re.S)[0]
    (out / "production-struct.inc").write_text(struct + "\n")
    hook = function("on_logind_manager_proxy_new_for_bus_finish")
    start = re.search(r"\n  (\w+) \(self\);\n\}$", hook)[1]
    names = ["on_resume_power_guard_expired", "notify_active_changed",
             "on_inhibit_suspend_finished", start, "on_logind_prepare_for_sleep",
             "phosh_screen_saver_manager_dispose", "on_primary_monitor_power_mode_changed",
             "on_lockscreen_manager_locked_changed"]
    if "\nshould_inhibit_suspend (" in source:
        names.insert(0, "should_inhibit_suspend")
    (out / "production.inc").write_text(
        f"#define REPLAY_START(self) {start}(self)\n"
        f"static void {start}(PhoshScreenSaverManager *);\n"
        + "\n\n".join(function(n) for n in names) + "\n")


def run(src, out):
    extract((src / "screen-saver-manager.c").read_text(), out)
    for name, interface, prefix in [
        ("login", "org.freedesktop.login1.Manager", "org.freedesktop.login1"),
        ("screen", "org.gnome.ScreenSaver", "org.gnome"),
    ]:
        subprocess.run(["gdbus-codegen", "--c-namespace", "PhoshDBus",
                        "--interface-prefix", prefix, "--generate-c-code", name,
                        src / "dbus" / (interface + ".xml")], cwd=out, check=True)
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-unix-2.0"],
                                    text=True)
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Werror=implicit-function-declaration",
                    "-I.", FIXTURE.resolve(), "login.c", "screen.c", *shlex.split(flags),
                    "-o", "test"], cwd=out, check=True)
    env = dict(os.environ, G_DEBUG="fatal-criticals")
    for key in ("DBUS_SESSION_BUS_ADDRESS", "DBUS_SYSTEM_BUS_ADDRESS", "DISPLAY", "WAYLAND_DISPLAY"):
        env.pop(key, None)
    for case in CASES:
        print("Running", case, flush=True)
        subprocess.run(["dbus-run-session", "--", "./test", case],
                       cwd=out, env=env, check=True, timeout=20)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(sys.argv[1]).resolve() / "src", Path(tmp))
