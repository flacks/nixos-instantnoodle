#!/usr/bin/env python3
"""Check production card policy and real D-Bus failures without an audio server."""

import os
from pathlib import Path
import re
import shlex
import shutil
import signal
import subprocess
import sys
import time
from xml.sax.saxutils import escape


def check_offline():
    env = dict(os.environ, PULSE_SERVER="unix:" + str(Path("missing-pulse").resolve()))
    env.pop("G_DEBUG", None)
    with Path("offline-daemon.log").open("w+") as log:
        daemon = subprocess.Popen(["src/callaudiod"], env=env, stdout=log, stderr=log)
        try:
            for _ in range(3):
                time.sleep(1)
                assert daemon.poll() is None, "Daemon exited during reconnection"
                for option in ("--select-mode", "--mute-mic", "--enable-speaker"):
                    client = subprocess.run(
                        ["tools/callaudiocli", option, "1"],
                        env=env,
                        capture_output=True,
                        text=True,
                        timeout=3,
                    )
                    assert client.returncode == 1, (
                        option,
                        client.returncode,
                        client.stderr,
                    )
                assert daemon.poll() is None
        finally:
            daemon.send_signal(signal.SIGTERM)
            daemon.wait(timeout=5)
        assert daemon.returncode == 0, daemon.returncode
        log.seek(0)
        assert "assertion failed" not in log.read().lower()
    print("Nine offline D-Bus requests failed promptly; daemon stayed alive.")


def main():
    if sys.argv[1] == "offline":
        check_offline()
        return
    # Exercise the installed preference schema with an isolated backend.
    # Builders never write a real user's dconf preferences.
    schemas = Path("media-schemas").resolve()
    schemas.mkdir(exist_ok=True)
    shutil.copy(Path(__file__).with_name("org.mobian-project.CallAudio.gschema.xml"), schemas)
    subprocess.run(["glib-compile-schemas", "--strict", str(schemas)], check=True)
    os.environ["GSETTINGS_SCHEMA_DIR"] = str(schemas)
    os.environ["GSETTINGS_BACKEND"] = "memory"
    source = Path(sys.argv[1]) / "src/cad-pulse.c"
    text = source.read_text()
    start = text.index("static gboolean card_supports_calls(")
    end = text.index("\n}\n", start) + 3
    policy = text[start:end]
    # These are explicit expected cases, including legacy speaker/earpiece
    # cards and rejection of ordinary speaker-only desktop audio devices.
    expected = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1]
    c = Path("card-policy-test.c")
    c.write_text(
        "#include <assert.h>\n#include <glib.h>\n"
        + policy
        + "\nint main(void) {\nconst int expected[] = {"
        + ",".join(map(str, expected))
        + "};\nfor (int i = 0; i < 16; i++) {\n"
        + "assert(card_supports_calls(!!(i & 8), !!(i & 4), !!(i & 2), !!(i & 1)) == expected[i]);\n"
        + "}\nreturn 0;\n}\n"
    )
    flags = shlex.split(
        subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "glib-2.0"], text=True
        )
    )
    subprocess.run(
        [
            os.environ["CC"],
            "-Wall",
            "-Wextra",
            "-Werror",
            str(c),
            *flags,
            "-o",
            "card-policy-test",
        ],
        check=True,
    )
    subprocess.run(["./card-policy-test"], check=True)
    route_test = Path(__file__).with_name("route-test.c").read_text()
    functions = []
    for name in (
        "voice_route_profile",
        "native_ready_profile",
        "set_card_profile",
        "set_speaker_profile",
    ):
        definition = re.search(r"\b" + re.escape(name) + r"\([^;{}]*\)\n\{", text)
        assert definition, name
        start = text.rfind("\nstatic ", 0, definition.start()) + 1
        end = text.index("\n}\n", start) + 3
        functions.append(text[start:end])
    Path("route-test.c").write_text(
        route_test.replace("/* PRODUCTION FUNCTIONS */", "\n".join(functions))
    )
    pulse_flags = shlex.split(
        subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "glib-2.0", "libpulse"], text=True
        )
    )
    subprocess.run(
        [
            os.environ["CC"],
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "route-test.c",
            *pulse_flags,
            "-o",
            "route-test",
        ],
        check=True,
    )
    subprocess.run(["./route-test"], check=True)
    start = text.index("void cad_pulse_select_mode(")
    end = text.index("\n}\n", start) + 3
    Path("default-mode-test.c").write_text(
        Path(__file__)
        .with_name("default-mode-test.c")
        .read_text()
        .replace("/* PRODUCTION SELECT MODE */", text[start:end])
    )
    subprocess.run(
        [
            os.environ["CC"],
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "default-mode-test.c",
            *pulse_flags,
            "-o",
            "default-mode-test",
        ],
        check=True,
    )
    subprocess.run(["./default-mode-test"], check=True)
    controller = Path(__file__).resolve().parent
    subprocess.run(
        [
            os.environ["CC"],
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            str(controller / "route-controller.c"),
            str(controller / "route-controller-test.c"),
            "-o",
            "route-controller-test",
        ],
        check=True,
    )
    subprocess.run(["./route-controller-test"], check=True)
    client_flags = shlex.split(
        subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gio-2.0", "json-glib-1.0"],
            text=True,
        )
    )
    subprocess.run(
        [
            os.environ["CC"],
            "-D_GNU_SOURCE",
            "-Wall",
            "-Wextra",
            "-Werror",
            str(controller / "route-client-test.c"),
            *client_flags,
            "-o",
            "route-client-test",
        ],
        check=True,
    )
    subprocess.run(["./route-client-test"], check=True, timeout=15)
    ready_functions = []
    for name in ("native_ready_cb", "operation_complete_cb"):
        definition = re.search(r"static void " + name + r"\([^;{}]*\)\n\{", text)
        assert definition, name
        end = text.index("\n}\n", definition.start()) + 3
        ready_functions.append(text[definition.start() : end])
    Path("ready-operation-test.c").write_text(
        (controller / "ready-operation-test.c")
        .read_text()
        .replace("/* PRODUCTION FUNCTIONS */", "\n".join(ready_functions))
    )
    ready_flags = shlex.split(
        subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gio-2.0", "libpulse"], text=True
        )
    )
    for name, source in (
        ("headset-test", controller / "headset-test.c"),
        ("native-ready-test", controller / "native-ready-test.c"),
        ("ready-operation-test", Path("ready-operation-test.c")),
        ("media-policy-test", controller / "media-policy-test.c"),
    ):
        subprocess.run(
            [
                os.environ["CC"],
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-parameter",
                "-I" + str(controller),
                str(source),
                *ready_flags,
                "-o",
                name,
            ],
            check=True,
        )
        subprocess.run(["./" + name], check=True, timeout=10)
    subprocess.run(
        [
            os.environ["CC"],
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            str(controller / "call-watch.c"),
            str(controller / "call-watch-test.c"),
            *ready_flags,
            "-o",
            "call-watch-test",
        ],
        check=True,
    )
    subprocess.run(
        [
            os.environ["CC"],
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-I" + str(controller),
            "-I../src",
            "-I../libcallaudio",
            "-Idata",
            "-Ilibcallaudio",
            "-DTEST_MANAGER",
            "../src/cad-manager.c",
            "data/callaudio-dbus.c",
            str(controller / "route-owner.c"),
            str(controller / "route-controller.c"),
            str(controller / "route-owner-test.c"),
            *ready_flags,
            "-o",
            "route-owner-test",
        ],
        check=True,
    )
    socket_flags = shlex.split(
        subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gio-2.0", "libpulse", "json-glib-1.0"],
            text=True,
        )
    )
    subprocess.run(
        [os.environ["CC"], "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
         "-Wno-unused-parameter", "-I" + str(controller), "-I../src", "-I../libcallaudio",
         "-Idata", "-Ilibcallaudio",
         *[str(controller / name) for name in (
             "route-owner.c", "route-controller.c", "route-client.c", "headset.c",
             "native-ready.c", "media-policy.c", "owner-client-test.c")],
         *socket_flags, "-o", "owner-client-test"],
        check=True,
    )
    subprocess.run(["./owner-client-test"], check=True, timeout=10)
    definition = re.search(r"static void pulseaudio_cleanup\([^;{}]*\)\n\{", text)
    assert definition
    end = text.index("\n}\n", definition.start()) + 3
    query_start = text.index("static void source_query_free(")
    query_end = text.index("\n}\n", query_start) + 3
    Path("owner-pulse-cleanup-test.c").write_text(
        (controller / "owner-pulse-cleanup-test.c")
        .read_text()
        .replace("/* PRODUCTION CLEANUP */", text[definition.start() : end])
        .replace("/* PRODUCTION QUERY FREE */", text[query_start:query_end])
    )
    subprocess.run(
        [
            os.environ["CC"],
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-I" + str(controller),
            "-I../src",
            "-I../libcallaudio",
            "-Idata",
            "-Ilibcallaudio",
            str(controller / "route-owner.c"),
            str(controller / "route-controller.c"),
            "owner-pulse-cleanup-test.c",
            *ready_flags,
            "-o",
            "owner-pulse-cleanup-test",
        ],
        check=True,
    )
    subprocess.run(["./owner-pulse-cleanup-test"], check=True, timeout=10)
    bus_config = Path("test-session.conf").resolve()
    bus_config.write_text(
        "<busconfig><type>session</type>"
        "<listen>unix:path="
        + escape(str(Path("test-session.sock").resolve()))
        + "</listen><auth>EXTERNAL</auth>"
        '<policy context="default"><allow send_destination="*"/>'
        '<allow receive_sender="*"/><allow own="*"/></policy></busconfig>\n'
    )
    subprocess.run(
        [
            "dbus-run-session",
            "--config-file=" + str(bus_config),
            "--",
            "./call-watch-test",
        ],
        check=True,
        timeout=20,
    )
    subprocess.run(
        [
            "dbus-run-session",
            "--config-file=" + str(bus_config),
            "--",
            "./route-owner-test",
        ],
        check=True,
        timeout=20,
    )
    subprocess.run(
        [
            "dbus-run-session",
            "--config-file=" + str(bus_config),
            "--",
            sys.executable,
            __file__,
            "offline",
        ],
        check=True,
        timeout=25,
    )
    print("All sixteen card-selection cases passed.")


if __name__ == "__main__":
    main()
