import asyncio
from pathlib import Path
import sys
import tempfile
import textwrap
import unittest

from dbus_next.aio import MessageBus


class AdapterIntegrationTests(unittest.IsolatedAsyncioTestCase):
    async def test_dbus_visibility_controls_hidden_keyboard_process(self):
        with tempfile.TemporaryDirectory() as tempdir:
            log_path = Path(tempdir) / "keyboard.log"
            keyboard_path = Path(tempdir) / "fake-keyboard"
            keyboard_path.write_text(
                textwrap.dedent(
                    f"""\
                    #!{sys.executable}
                    import signal
                    import sys
                    import time

                    log_path = {str(log_path)!r}

                    def record(message):
                        with open(log_path, "a", encoding="utf-8") as log:
                            log.write(message + "\\n")
                            log.flush()

                    # Model wvkbd's real startup window: it only blocks its
                    # control signals after Wayland and keyboard initialization.
                    time.sleep(0.2)
                    handled = {{
                        signal.SIGUSR1,
                        signal.SIGUSR2,
                        signal.SIGTERM,
                        signal.SIGINT,
                        signal.SIGPIPE,
                    }}
                    signal.signal(signal.SIGUSR1, lambda *_: record("hidden"))
                    signal.signal(signal.SIGUSR2, lambda *_: record("visible"))
                    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
                    signal.pthread_sigmask(signal.SIG_UNBLOCK, handled)
                    record("started " + " ".join(sys.argv[1:]))
                    while True:
                        time.sleep(0.05)
                    """
                ),
                encoding="utf-8",
            )
            keyboard_path.chmod(0o755)

            adapter_path = Path(__file__).parents[1] / "phosh_wvkbd_adapter.py"
            adapter = await asyncio.create_subprocess_exec(
                sys.executable,
                str(adapter_path),
                "--keyboard",
                str(keyboard_path),
            )
            bus = await MessageBus().connect()
            try:
                dbus_introspection = await bus.introspect(
                    "org.freedesktop.DBus", "/org/freedesktop/DBus"
                )
                dbus_proxy = bus.get_proxy_object(
                    "org.freedesktop.DBus",
                    "/org/freedesktop/DBus",
                    dbus_introspection,
                ).get_interface("org.freedesktop.DBus")

                for _ in range(100):
                    if await dbus_proxy.call_name_has_owner("sm.puri.OSK0"):
                        break
                    if adapter.returncode is not None:
                        self.fail(f"adapter exited with {adapter.returncode}")
                    await asyncio.sleep(0.02)
                else:
                    self.fail("adapter did not acquire sm.puri.OSK0")

                introspection = await bus.introspect("sm.puri.OSK0", "/sm/puri/OSK0")
                proxy = bus.get_proxy_object(
                    "sm.puri.OSK0", "/sm/puri/OSK0", introspection
                )
                osk = proxy.get_interface("sm.puri.OSK0")
                properties = proxy.get_interface("org.freedesktop.DBus.Properties")

                visible = await properties.call_get("sm.puri.OSK0", "Visible")
                self.assertFalse(visible.value)

                await osk.call_set_visible(True)
                await self._wait_for_line(log_path, "visible")
                visible = await properties.call_get("sm.puri.OSK0", "Visible")
                self.assertTrue(visible.value)

                await osk.call_set_visible(False)
                await self._wait_for_line(log_path, "hidden")
                self.assertIn("started --hidden", log_path.read_text(encoding="utf-8"))
            finally:
                bus.disconnect()
                if adapter.returncode is None:
                    adapter.terminate()
                await adapter.wait()

    async def test_wayland_input_method_events_control_keyboard_and_dbus_state(self):
        with tempfile.TemporaryDirectory() as tempdir:
            tempdir = Path(tempdir)
            log_path = tempdir / "keyboard.log"
            monitor_log = tempdir / "monitor.log"
            activate = tempdir / "activate"
            deactivate = tempdir / "deactivate"
            keyboard_path = tempdir / "fake-keyboard"
            monitor_path = tempdir / "fake-input-method-monitor"

            keyboard_path.write_text(
                textwrap.dedent(
                    f"""\
                    #!{sys.executable}
                    import signal
                    import sys
                    import time

                    log_path = {str(log_path)!r}

                    def record(message):
                        with open(log_path, "a", encoding="utf-8") as log:
                            log.write(message + "\\n")
                            log.flush()

                    signal.signal(signal.SIGUSR1, lambda *_: record("hidden"))
                    signal.signal(signal.SIGUSR2, lambda *_: record("visible"))
                    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
                    signal.pthread_sigmask(signal.SIG_UNBLOCK, {{
                        signal.SIGUSR1, signal.SIGUSR2, signal.SIGTERM,
                        signal.SIGINT, signal.SIGPIPE,
                    }})
                    record("started " + " ".join(sys.argv[1:]))
                    while True:
                        time.sleep(0.05)
                    """
                ),
                encoding="utf-8",
            )
            keyboard_path.chmod(0o755)

            monitor_path.write_text(
                textwrap.dedent(
                    f"""\
                    #!{sys.executable}
                    import pathlib
                    import time

                    log = pathlib.Path({str(monitor_log)!r})
                    activate = pathlib.Path({str(activate)!r})
                    deactivate = pathlib.Path({str(deactivate)!r})
                    log.write_text("started\\n", encoding="utf-8")
                    while not activate.exists():
                        time.sleep(0.02)
                    print("active", flush=True)
                    while not deactivate.exists():
                        time.sleep(0.02)
                    print("inactive", flush=True)
                    while True:
                        time.sleep(0.05)
                    """
                ),
                encoding="utf-8",
            )
            monitor_path.chmod(0o755)

            adapter_path = Path(__file__).parents[1] / "phosh_wvkbd_adapter.py"
            adapter = await asyncio.create_subprocess_exec(
                sys.executable,
                str(adapter_path),
                "--keyboard",
                str(keyboard_path),
                "--input-method-monitor",
                str(monitor_path),
            )
            bus = await MessageBus().connect()
            try:
                dbus_introspection = await bus.introspect(
                    "org.freedesktop.DBus", "/org/freedesktop/DBus"
                )
                dbus_proxy = bus.get_proxy_object(
                    "org.freedesktop.DBus",
                    "/org/freedesktop/DBus",
                    dbus_introspection,
                ).get_interface("org.freedesktop.DBus")
                for _ in range(100):
                    if await dbus_proxy.call_name_has_owner("sm.puri.OSK0"):
                        break
                    if adapter.returncode is not None:
                        self.fail(f"adapter exited with {adapter.returncode}")
                    await asyncio.sleep(0.02)
                else:
                    self.fail("adapter did not acquire sm.puri.OSK0")

                introspection = await bus.introspect("sm.puri.OSK0", "/sm/puri/OSK0")
                proxy = bus.get_proxy_object(
                    "sm.puri.OSK0", "/sm/puri/OSK0", introspection
                )
                properties = proxy.get_interface("org.freedesktop.DBus.Properties")

                await self._wait_for_line(monitor_log, "started")
                activate.touch()
                await self._wait_for_line(log_path, "visible")
                visible = await properties.call_get("sm.puri.OSK0", "Visible")
                self.assertTrue(visible.value)

                deactivate.touch()
                await self._wait_for_line(log_path, "hidden")
                visible = await properties.call_get("sm.puri.OSK0", "Visible")
                self.assertFalse(visible.value)
            finally:
                bus.disconnect()
                if adapter.returncode is None:
                    adapter.terminate()
                await adapter.wait()

    async def test_monitor_exit_restarts_monitor_without_restarting_keyboard(self):
        with tempfile.TemporaryDirectory() as tempdir:
            tempdir = Path(tempdir)
            log_path = tempdir / "keyboard.log"
            monitor_count = tempdir / "monitor-count"
            keyboard_path = tempdir / "fake-keyboard"
            monitor_path = tempdir / "fake-input-method-monitor"

            keyboard_path.write_text(
                textwrap.dedent(
                    f"""\
                    #!{sys.executable}
                    import signal
                    import sys
                    import time

                    log_path = {str(log_path)!r}

                    def record(message):
                        with open(log_path, "a", encoding="utf-8") as log:
                            log.write(message + "\\n")
                            log.flush()

                    signal.signal(signal.SIGUSR1, lambda *_: record("hidden"))
                    signal.signal(signal.SIGUSR2, lambda *_: record("visible"))
                    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
                    signal.pthread_sigmask(signal.SIG_UNBLOCK, {{
                        signal.SIGUSR1, signal.SIGUSR2, signal.SIGTERM,
                        signal.SIGINT, signal.SIGPIPE,
                    }})
                    record("started " + " ".join(sys.argv[1:]))
                    while True:
                        time.sleep(0.05)
                    """
                ),
                encoding="utf-8",
            )
            keyboard_path.chmod(0o755)

            monitor_path.write_text(
                textwrap.dedent(
                    f"""\
                    #!{sys.executable}
                    import pathlib
                    import sys
                    import time

                    count_path = pathlib.Path({str(monitor_count)!r})
                    count = int(count_path.read_text() if count_path.exists() else "0") + 1
                    count_path.write_text(str(count), encoding="utf-8")
                    if count == 1:
                        sys.exit(1)
                    while True:
                        time.sleep(0.05)
                    """
                ),
                encoding="utf-8",
            )
            monitor_path.chmod(0o755)

            adapter_path = Path(__file__).parents[1] / "phosh_wvkbd_adapter.py"
            adapter = await asyncio.create_subprocess_exec(
                sys.executable,
                str(adapter_path),
                "--keyboard",
                str(keyboard_path),
                "--input-method-monitor",
                str(monitor_path),
            )
            bus = await MessageBus().connect()
            try:
                dbus_introspection = await bus.introspect(
                    "org.freedesktop.DBus", "/org/freedesktop/DBus"
                )
                dbus_proxy = bus.get_proxy_object(
                    "org.freedesktop.DBus",
                    "/org/freedesktop/DBus",
                    dbus_introspection,
                ).get_interface("org.freedesktop.DBus")
                for _ in range(150):
                    if (
                        await dbus_proxy.call_name_has_owner("sm.puri.OSK0")
                        and monitor_count.exists()
                        and int(monitor_count.read_text(encoding="utf-8")) >= 2
                    ):
                        break
                    if adapter.returncode is not None:
                        self.fail(f"adapter exited with {adapter.returncode}")
                    await asyncio.sleep(0.02)
                else:
                    self.fail("adapter did not preserve service while restarting monitor")

                introspection = await bus.introspect("sm.puri.OSK0", "/sm/puri/OSK0")
                proxy = bus.get_proxy_object(
                    "sm.puri.OSK0", "/sm/puri/OSK0", introspection
                )
                osk = proxy.get_interface("sm.puri.OSK0")
                await osk.call_set_visible(True)
                await self._wait_for_line(log_path, "visible")
                starts = [
                    line
                    for line in log_path.read_text(encoding="utf-8").splitlines()
                    if line.startswith("started ")
                ]
                self.assertEqual(starts, ["started --hidden"])
            finally:
                bus.disconnect()
                if adapter.returncode is None:
                    adapter.terminate()
                await adapter.wait()

    async def _wait_for_line(self, path, expected):
        for _ in range(100):
            if path.exists() and expected in path.read_text(encoding="utf-8").splitlines():
                return
            await asyncio.sleep(0.02)
        self.fail(f"did not observe {expected!r} in {path}")


if __name__ == "__main__":
    unittest.main()
