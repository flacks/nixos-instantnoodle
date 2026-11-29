"""Keep the real sensor active only while a loopback capture client streams."""
import argparse
import asyncio
import os
import signal


async def follow_demand(events, start, stop):
    async def named():
        async for count in events:
            yield ("rear", count)
    async def selected(_):
        await start()
    await follow_camera_demand(named(), selected, stop)


PLANAR_MODES = {
    'rear': {(1280, 960, 15), (1920, 1080, 30), (1920, 1080, 60),
             (3840, 2160, 30), (3840, 2160, 60), (3992, 3000, 15)},
    'front': {(640, 480, 15), (1280, 960, 15), (1920, 1080, 30), (2320, 1748, 30)},
}


def parse_demand(line, planar=False, side='rear'):
    if line == b'0\n':
        return 0
    if not planar and line == b'1\n':
        return 1
    if planar:
        for mode in PLANAR_MODES[side]:
            if line == ("1 %d %d %d\n" % mode).encode("ascii"):
                return mode
    raise ValueError('Invalid camera demand event')


async def follow_camera_demand(events, start, stop):
    """Newest requested side owns the one physical pipeline; always join release."""
    requested = {}
    active = None
    try:
        async for side, demand in events:
            plain = type(demand) is int and demand in (0, 1)
            video = type(demand) is tuple and demand in PLANAR_MODES.get(side, ())
            if side not in ('rear', 'front') or not (plain or video):
                raise ValueError('Invalid camera demand event')
            if demand == 0:
                requested.pop(side, None)
            elif requested.get(side) != demand:
                # A rate change can replace an intervening zero in the V4L event ring.
                requested.pop(side, None)
                requested[side] = demand
            wanted = next(reversed(requested.items()), None)
            if active != wanted:
                if active is not None:
                    await stop()
                    active = None
                if wanted is not None:
                    active = wanted
                    side, mode = wanted
                    if mode == 1:
                        await start(side)
                    else:
                        await start(side, *mode)
    finally:
        if active is not None:
            await stop()


async def terminate(process):
    if process.returncode is None:
        try:
            os.killpg(process.pid, signal.SIGINT)
        except ProcessLookupError:
            pass
        try:
            await asyncio.wait_for(process.wait(), 4)
        except TimeoutError:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            await process.wait()


class Producer:
    def __init__(self, feed):
        self.feed = feed
        self.child = None
        self.release = None

    async def start(self, *mode):
        self.child = await asyncio.create_subprocess_exec(self.feed, *map(str, mode),
            stdin=asyncio.subprocess.DEVNULL, start_new_session=True)
        return self.child

    async def stop(self):
        if self.child is None:
            return
        if self.release is None:
            self.release = asyncio.create_task(terminate(self.child))
        try:
            await asyncio.shield(self.release)
        except asyncio.CancelledError:
            # Keep ownership and finish reaping even when service shutdown
            # interrupts an already-running consumer-close operation.
            await self.release
            raise
        finally:
            if self.release.done() and not self.release.cancelled() and self.release.exception() is None:
                self.child = None
                self.release = None


async def serve(args):
    producer = Producer(args.feed)
    monitors = set()
    watchers = []
    readers = []
    tasks = []
    failed = asyncio.get_running_loop().create_future()
    queue = asyncio.Queue(maxsize=32)
    feeds = {'rear': args.feed}
    devices = {'rear': args.device}
    if args.front_device is not None:
        devices['front'] = args.front_device
        feeds['front'] = args.front_feed

    planar_for = {'rear': args.planar_rear, 'front': args.planar_front}

    async def read(side, watcher):
        try:
            while line := await watcher.stdout.readline():
                await queue.put((side, parse_demand(line, planar_for[side], side)))
            raise RuntimeError('Camera demand watcher ended')
        except asyncio.CancelledError:
            raise
        except Exception as error:
            await queue.put(error)

    async def events():
        while True:
            item = await queue.get()
            if isinstance(item, Exception):
                raise item
            yield item

    async def start(side, *mode):
        producer.feed = feeds[side]
        child = await producer.start(*mode)
        async def exited(process):
            await process.wait()
            if producer.child is process and producer.release is None and not failed.done():
                failed.set_exception(RuntimeError('Camera producer ended while requested'))
        task = asyncio.create_task(exited(child))
        monitors.add(task)
        task.add_done_callback(monitors.discard)
        print('Android camera producer started: ' + side, flush=True)

    async def stop():
        await producer.stop()
        print('Android camera producer released', flush=True)

    stop_requested = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGTERM, signal.SIGINT):
        loop.add_signal_handler(sig, stop_requested.set)
    try:
        for side, device in devices.items():
            options = ['--planar'] if planar_for[side] else []
            watcher = await asyncio.create_subprocess_exec(args.watcher, device, *options,
                stdout=asyncio.subprocess.PIPE, limit=64, start_new_session=True)
            watchers.append(watcher)
            readers.append(asyncio.create_task(read(side, watcher)))
        tasks = [asyncio.create_task(follow_camera_demand(events(), start, stop)),
                 asyncio.create_task(stop_requested.wait())]
        done, _ = await asyncio.wait([*tasks, failed], return_when=asyncio.FIRST_COMPLETED)
        for task in done:
            task.result()
    finally:
        for task in [*tasks, *readers, failed]:
            task.cancel()
        await asyncio.gather(*tasks, *readers, failed, return_exceptions=True)
        await producer.stop()
        for watcher in watchers:
            await terminate(watcher)
        await asyncio.gather(*monitors, return_exceptions=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--watcher', required=True)
    parser.add_argument('--device', default='/dev/video42')
    parser.add_argument('--feed', required=True)
    parser.add_argument('--planar-rear', action='store_true')
    parser.add_argument('--planar-front', action='store_true')
    parser.add_argument('--front-device')
    parser.add_argument('--front-feed')
    args = parser.parse_args()
    if bool(args.front_device) != bool(args.front_feed):
        parser.error('Both front-device and front-feed are required together')
    asyncio.run(serve(args))
