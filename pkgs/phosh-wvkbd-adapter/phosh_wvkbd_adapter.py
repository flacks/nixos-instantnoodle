#!/usr/bin/env python3

import argparse
import asyncio
import signal

from dbus_next.aio import MessageBus
from dbus_next.constants import PropertyAccess
from dbus_next.service import ServiceInterface, dbus_property, method


class KeyboardController:
    def __init__(self, process, *, visible=False):
        self.process = process
        self.visible = visible

    def set_visible(self, visible):
        if self.process.returncode is not None:
            raise RuntimeError("wvkbd is not running")
        if self.visible == visible:
            return False

        self.process.send_signal(signal.SIGUSR2 if visible else signal.SIGUSR1)
        self.visible = visible
        return True


class OskInterface(ServiceInterface):
    def __init__(self, controller):
        super().__init__("sm.puri.OSK0")
        self.controller = controller

    @method()
    def SetVisible(self, visible: "b"):
        if self.controller.set_visible(visible):
            self.emit_properties_changed({"Visible": self.controller.visible})

    @dbus_property(access=PropertyAccess.READ)
    def Visible(self) -> "b":
        return self.controller.visible


def apply_input_method_state(state, interface):
    if state not in {"active", "inactive"}:
        raise ValueError(f"invalid input-method state: {state!r}")
    interface.SetVisible(state == "active")


async def consume_input_method_states(command, interface):
    while True:
        process = await asyncio.create_subprocess_exec(
            command, stdout=asyncio.subprocess.PIPE
        )
        assert process.stdout is not None
        try:
            while line := await process.stdout.readline():
                apply_input_method_state(line.decode("utf-8").strip(), interface)
            await process.wait()
        except asyncio.CancelledError:
            if process.returncode is None:
                process.terminate()
                await process.wait()
            raise
        await asyncio.sleep(1)


async def run_adapter(keyboard, input_method_monitor, keyboard_args):
    handled_signals = {
        signal.SIGUSR1,
        signal.SIGUSR2,
        signal.SIGTERM,
        signal.SIGINT,
        signal.SIGPIPE,
    }
    previous_mask = signal.pthread_sigmask(signal.SIG_BLOCK, handled_signals)
    try:
        process = await asyncio.create_subprocess_exec(
            keyboard, "--hidden", *keyboard_args
        )
    finally:
        signal.pthread_sigmask(signal.SIG_SETMASK, previous_mask)

    controller = KeyboardController(process)
    interface = OskInterface(controller)
    bus = await MessageBus().connect()
    bus.export("/sm/puri/OSK0", interface)
    await bus.request_name("sm.puri.OSK0")

    monitor_states = None
    if input_method_monitor:
        monitor_states = asyncio.create_task(
            consume_input_method_states(input_method_monitor, interface)
        )

    stop = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sent_signal in (signal.SIGINT, signal.SIGTERM):
        loop.add_signal_handler(sent_signal, stop.set)

    process_wait = asyncio.create_task(process.wait())
    stop_wait = asyncio.create_task(stop.wait())
    waiters = {process_wait, stop_wait}
    if monitor_states:
        waiters.add(monitor_states)
    done, pending = await asyncio.wait(waiters, return_when=asyncio.FIRST_COMPLETED)
    for task in pending:
        task.cancel()

    if stop_wait in done:
        if monitor_states:
            monitor_states.cancel()
            try:
                await monitor_states
            except asyncio.CancelledError:
                pass
        if process.returncode is None:
            process.terminate()
            await process.wait()
        return 0

    if monitor_states and monitor_states in done:
        if process.returncode is None:
            process.terminate()
            await process.wait()
        return monitor_states.result()

    raise RuntimeError(f"wvkbd exited unexpectedly with status {process.returncode}")


def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--keyboard", required=True)
    parser.add_argument("--input-method-monitor")
    parser.add_argument("keyboard_args", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if args.keyboard_args[:1] == ["--"]:
        args.keyboard_args = args.keyboard_args[1:]
    return args


def main():
    args = parse_args()
    return asyncio.run(
        run_adapter(args.keyboard, args.input_method_monitor, args.keyboard_args)
    )


if __name__ == "__main__":
    raise SystemExit(main())
