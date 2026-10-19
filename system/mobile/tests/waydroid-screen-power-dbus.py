import asyncio,os,sys
from dbus_next.aio import MessageBus
from dbus_next.service import ServiceInterface,dbus_property
from dbus_next.constants import PropertyAccess

NAME='org.gnome.Mutter.DisplayConfig'
PATH='/org/gnome/Mutter/DisplayConfig'
class Display(ServiceInterface):
    def __init__(self):
        super().__init__(NAME)
        self.mode=0
    @dbus_property(access=PropertyAccess.READ)
    def PowerSaveMode(self)->'i': return self.mode
    def set_mode(self, mode):
        self.mode=mode
        self.emit_properties_changed({'PowerSaveMode':mode})

async def main():
    bus=await MessageBus().connect()
    display=Display();bus.export(PATH,display);await bus.request_name(NAME)
    process=await asyncio.create_subprocess_exec(sys.executable,sys.argv[1],'watch',stdout=asyncio.subprocess.PIPE,stderr=asyncio.subprocess.PIPE)
    async def expect(wanted):
        async with asyncio.timeout(5):
            while True:
                line=await process.stdout.readline()
                if not line:
                    raise AssertionError((await process.stderr.read()).decode())
                if line.strip().decode()==wanted: return
    try:
        await expect('0')
        display.set_mode(3);await expect('3')
        display.set_mode(0);await expect('0')
        display.set_mode(-1);await expect('unknown')
        await bus.release_name(NAME);await expect('unknown')
        display.mode=3
        await bus.request_name(NAME);await expect('3')
        for mode in [0,3,0,3,0]:
            display.set_mode(mode);await expect(str(mode))
        print('PASS: startup, off/on, unknown, owner loss/replacement, repeated cycles')
    finally:

        if process.returncode is None: process.terminate()
        await process.wait()
        bus.disconnect()
asyncio.run(main())
