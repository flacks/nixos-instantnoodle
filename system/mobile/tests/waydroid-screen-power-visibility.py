"""Exercise the real observer with session D-Bus and a controlled event source."""
import asyncio
import os
from pathlib import Path
import sys
import tempfile
from dbus_next.aio import MessageBus
from dbus_next.service import ServiceInterface, dbus_property
from dbus_next.constants import PropertyAccess

NAME = 'org.gnome.Mutter.DisplayConfig'
PATH = '/org/gnome/Mutter/DisplayConfig'


class Display(ServiceInterface):
    def __init__(self):
        super().__init__(NAME)
        self.mode = 0

    @dbus_property(access=PropertyAccess.READ)
    def PowerSaveMode(self) -> 'i':
        return self.mode

    def set_mode(self, mode):
        self.mode = mode
        self.emit_properties_changed({'PowerSaveMode': mode})


async def main():
    bus = await MessageBus().connect()
    display = Display()
    bus.export(PATH, display)
    await bus.request_name(NAME)
    with tempfile.TemporaryDirectory() as directory:
        control = str(Path(directory) / 'control.sock')
        connected = asyncio.Queue()

        async def accept(reader, writer):
            await connected.put((reader, writer))

        server = await asyncio.start_unix_server(accept, path=control)
        helper = Path(directory) / 'visibility'
        helper.write_text('#!' + sys.executable + '\n' +
                          'import os,socket\n' +
                          's=socket.socket(socket.AF_UNIX);s.connect(' + repr(control) + ')\n' +
                          'print("visible",flush=True)\n' +
                          'for line in s.makefile():print(line.strip(),flush=True)\n')
        helper.chmod(0o700)
        process = await asyncio.create_subprocess_exec(
            sys.executable, sys.argv[1], 'watch', '--visibility-helper', str(helper),
            stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)

        async def expect(wanted):
            async with asyncio.timeout(5):
                while True:
                    line = await process.stdout.readline()
                    if not line:
                        raise AssertionError((await process.stderr.read()).decode())
                    if line.strip().decode() == wanted:
                        return

        writers = []
        try:
            await expect('0')
            reader, writer = await asyncio.wait_for(connected.get(), 5)
            writers.append(writer)
            writer.write(b'hidden\n')
            await writer.drain()
            await expect('3')
            writer.write(b'visible\n')
            await writer.drain()
            await expect('0')
            display.set_mode(3)
            await expect('3')
            writer.write(b'visible\n')
            await writer.drain()
            await expect('3')
            display.set_mode(0)
            await expect('0')
            writer.write(b'hidden\n')
            await writer.drain()
            await expect('3')
            writer.close()
            await writer.wait_closed()
            await expect('0')  # A dead observer releases only hidden-window sleep.
            reader, writer = await asyncio.wait_for(connected.get(), 5)
            writers.append(writer)
            await expect('0')
            writer.write(b'hidden\n')
            await writer.drain()
            await expect('3')
            await bus.release_name(NAME)
            await expect('unknown')
            display.mode = 0
            await bus.request_name(NAME)
            await expect('3')
            print('PASS: hidden/visible, physical blank, observer recovery, display-owner replacement')
        finally:
            if process.returncode is None:
                process.terminate()
            await process.wait()
            for writer in writers:
                writer.close()
                await writer.wait_closed()
            server.close()
            await server.wait_closed()
            bus.disconnect()


asyncio.run(main())
