"""Exercise producer lifetime without a camera or Android account."""
import asyncio
import importlib.util
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('camera_demand', Path(__file__).with_name('demand.py'))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class LifetimeTests(unittest.IsolatedAsyncioTestCase):
    async def test_failed_replacement_is_released_before_recovery(self):
        actions = []
        async def events():
            yield ('rear', 1)
            yield ('front', 1)
        async def start(side):
            actions.append(('start', side))
            if side == 'front':
                raise OSError('Replacement could not start')
        async def stop():
            actions.append(('stop', None))
        with self.assertRaises(OSError):
            await module.follow_camera_demand(events(), start, stop)
        self.assertEqual(actions, [('start', 'rear'), ('stop', None),
                                   ('start', 'front'), ('stop', None)])

    async def test_switch_releases_old_sensor_before_starting_next(self):
        self.assertTrue(hasattr(module, 'follow_camera_demand'), 'Two-camera demand ownership is missing')
        actions=[]
        active=None
        async def events():
            for item in [('rear',0),('front',0),('rear',1),('front',1),('rear',0),('front',0)]:
                yield item
        async def start(side):
            nonlocal active
            self.assertIsNone(active)
            active=side;actions.append(('start',side))
        async def stop():
            nonlocal active
            await asyncio.sleep(0)
            actions.append(('stop',active));active=None
        await module.follow_camera_demand(events(),start,stop)
        self.assertEqual(actions,[('start','rear'),('stop','rear'),('start','front'),('stop','front')])

    async def test_rear_mode_change_releases_old_writer_even_without_zero_event(self):
        actions = []
        async def events():
            for line in [b'0\n', b'1 1920 1080 30\n', b'1 1920 1080 30\n',
                         b'1 1920 1080 60\n', b'1 3840 2160 60\n', b'0\n']:
                yield 'rear', module.parse_demand(line, planar=True)
        async def start(side, *mode):
            actions.append((side, *mode))
        async def stop():
            await asyncio.sleep(0)
            actions.append('stop')
        await module.follow_camera_demand(events(), start, stop)
        self.assertEqual(actions, [('rear',1920,1080,30), 'stop', ('rear',1920,1080,60),
                                   'stop', ('rear',3840,2160,60), 'stop'])

    def test_rear_binned_still_uses_its_fixed_interval(self):
        event = b'1 3992 3000 15\n'
        self.assertEqual(module.parse_demand(event, planar=True), (3992, 3000, 15))
        with self.assertRaises(ValueError):
            module.parse_demand(b'1 3992 3000 60\n', planar=True)
        with self.assertRaises(ValueError):
            module.parse_demand(event, planar=True, side='front')

    async def test_front_modes_reopen_and_reject_rear_only_rates(self):
        modes = [(640, 480, 15), (1280, 960, 15), (1920, 1080, 30), (2320, 1748, 30)]
        actions = []
        async def events():
            for mode in modes:
                line = ('1 %d %d %d\n' % mode).encode()
                yield 'front', module.parse_demand(line, planar=True, side='front')
            yield 'front', 0
        async def start(side, *mode):
            actions.append((side, *mode))
        async def stop():
            actions.append('stop')
        await module.follow_camera_demand(events(), start, stop)
        self.assertEqual(actions, [item for mode in modes for item in [('front', *mode), 'stop']])
        for side, line in [('front', b'1 1920 1080 60\n'), ('rear', b'1 2320 1748 30\n')]:
            with self.assertRaises(ValueError):
                module.parse_demand(line, planar=True, side=side)

    def test_planar_mode_events_are_distinct_from_legacy_demand(self):
        self.assertEqual(module.parse_demand(b'1\n'), 1)
        self.assertEqual(module.parse_demand(b'1 1280 960 15\n', planar=True), (1280,960,15))
        for line, planar in [(b'1\n', True), (b'1 1920 1080 60\n', False),
                             (b'1 1280 960 60\n', True), (b'1 3840 2160 600\n', True)]:
            with self.subTest(line=line, planar=planar), self.assertRaises(ValueError):
                module.parse_demand(line, planar)

    async def exercise(self, counts, fail=False):
        actions = []
        async def events():
            for count in counts:
                yield count
            if fail:
                raise OSError('device removed')
        async def start(): actions.append('start')
        async def stop(): actions.append('stop')
        try:
            await module.follow_demand(events(), start, stop)
        except OSError:
            if not fail: raise
        return actions

    async def test_idle_and_duplicate_notifications_do_not_capture(self):
        self.assertEqual(await self.exercise([0, 0]), [])
        self.assertEqual(await self.exercise([0, 1, 1, 0, 0, 1, 0]), ['start', 'stop', 'start', 'stop'])

    async def test_consumer_exit_or_device_loss_releases_camera(self):
        self.assertEqual(await self.exercise([1]), ['start', 'stop'])
        self.assertEqual(await self.exercise([1], fail=True), ['start', 'stop'])

    async def test_cancellation_awaits_release(self):
        actions = []
        started = asyncio.Event()
        async def events():
            yield 1
            await asyncio.Future()
        async def start(): actions.append('start'); started.set()
        async def stop(): await asyncio.sleep(0); actions.append('stop')
        task = asyncio.create_task(module.follow_demand(events(), start, stop))
        await started.wait()
        task.cancel()
        with self.assertRaises(asyncio.CancelledError): await task
        self.assertEqual(actions, ['start', 'stop'])

    async def test_cancel_during_stop_keeps_child_until_reaped(self):
        producer = module.Producer('unused')
        child = object()
        producer.child = child
        stopping = asyncio.Event()
        reaped = asyncio.Event()
        async def delayed_termination(process):
            self.assertIs(process, child)
            stopping.set()
            await reaped.wait()
        with patch.object(module, 'terminate', delayed_termination):
            task = asyncio.create_task(producer.stop())
            await stopping.wait()
            task.cancel()
            await asyncio.sleep(0)
            self.assertIs(producer.child, child)
            self.assertFalse(task.done())
            reaped.set()
            with self.assertRaises(asyncio.CancelledError): await task
            self.assertIsNone(producer.child)


if __name__ == '__main__': unittest.main()
