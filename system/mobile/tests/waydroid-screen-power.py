import asyncio
import importlib.util
import pathlib
import sys
import unittest

spec = importlib.util.spec_from_file_location('screen_power', sys.argv.pop(1))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

class Device:
    def __init__(self, state='Awake', running='RUNNING', booted='1'):
        self.state, self.running, self.booted = state, running, booted
        self.calls = []
        self.fail_input = False
        self.ignore_input = False

    async def __call__(self, *args):
        self.calls.append(args)
        if args == ('status',): return self.running
        if args == ('getprop', 'sys.boot_completed'): return self.booted
        if args == ('dumpsys', 'power'): return f'  mWakefulness={self.state}\n'
        if args[:3] == ('cmd', 'input', 'keyevent'):
            if self.fail_input: raise RuntimeError('command failed')
            if not self.ignore_input:
                self.state = 'Awake' if args[3] == 'KEYCODE_WAKEUP' else 'Asleep'
            return ''
        raise AssertionError(args)

    def keys(self): return [x[3] for x in self.calls if x[:3] == ('cmd','input','keyevent')]

class AndroidTests(unittest.IsolatedAsyncioTestCase):
    async def test_display_cycle_keeps_container_running(self):
        device = Device()
        adapter = module.Android(device)
        self.assertTrue(await adapter.set_screen(False))
        self.assertEqual(device.state, 'Asleep')
        self.assertTrue(await adapter.set_screen(True))
        self.assertEqual(device.keys(), ['KEYCODE_SLEEP', 'KEYCODE_WAKEUP'])
        self.assertEqual(device.running, 'RUNNING')

    async def test_unchanged_state_needs_no_key(self):
        device = Device(state='Asleep')
        self.assertTrue(await module.Android(device).set_screen(False))
        self.assertEqual(device.keys(), [])

    async def test_does_not_thaw_or_start_container(self):
        for state in ['STOPPED','FROZEN']:
            device = Device(running=state)
            self.assertFalse(await module.Android(device).set_screen(True))
            self.assertEqual(device.calls, [('status',)])

    async def test_waits_for_android_readiness(self):
        device = Device(booted='0')
        adapter = module.Android(device)
        self.assertFalse(await adapter.set_screen(False))
        self.assertEqual(device.keys(), [])
        device.booted = '1'
        self.assertTrue(await adapter.set_screen(False))

    async def test_failed_transition_retries(self):
        device = Device()
        adapter = module.Android(device)
        device.fail_input = True
        self.assertFalse(await adapter.set_screen(False))
        device.fail_input = False
        self.assertTrue(await adapter.set_screen(False))

    async def test_command_ack_is_not_state_confirmation(self):
        device = Device()
        device.ignore_input = True
        self.assertFalse(await module.Android(device).set_screen(False))

    async def test_framework_restart_is_reconciled(self):
        device = Device(state='Asleep')
        adapter = module.Android(device)
        self.assertTrue(await adapter.set_screen(False))
        device.state = 'Awake'
        self.assertTrue(await adapter.set_screen(False))
        self.assertEqual(device.keys(), ['KEYCODE_SLEEP'])

    async def test_unknown_android_state_is_not_mutated(self):
        device = Device(state='unknown')
        self.assertFalse(await module.Android(device).set_screen(False))
        self.assertEqual(device.keys(), [])

class ControllerTests(unittest.IsolatedAsyncioTestCase):
    async def test_hidden_window_sleeps_android_while_host_display_is_on(self):
        device = Device()
        controller = module.Controller(module.Android(device))
        controller.update(module.effective_mode(0, 'hidden'))
        await controller.reconcile()
        self.assertEqual(device.state, 'Asleep')
        self.assertEqual(device.keys(), ['KEYCODE_SLEEP'])

    async def test_unknown_visibility_restores_host_display_policy(self):
        device = Device()
        controller = module.Controller(module.Android(device))
        controller.update(module.effective_mode(0, 'hidden'))
        await controller.reconcile()
        controller.update(module.effective_mode(0, 'unknown'))
        await controller.reconcile()
        self.assertEqual(device.state, 'Awake')
        for mode in (1, 2, 3):
            self.assertEqual(module.effective_mode(mode, 'visible'), mode)
        for invalid in (None, True, False, '0', -1, 4):
            self.assertIsNone(module.effective_mode(invalid, 'hidden'))

    async def test_host_blank_and_wake(self):
        device = Device()
        controller = module.Controller(module.Android(device))
        controller.update(3)
        await controller.reconcile()
        self.assertEqual(device.state, 'Asleep')
        controller.update(0)
        await controller.reconcile()
        self.assertEqual(device.state, 'Awake')

    async def test_unknown_host_does_not_sleep_android(self):
        device = Device()
        controller = module.Controller(module.Android(device))
        for invalid in [None, -1, 9, '3', True]:
            controller.update(invalid)
            await controller.reconcile()
        self.assertEqual(device.calls, [])

    async def test_lost_host_authority_releases_sleep(self):
        device = Device()
        controller = module.Controller(module.Android(device))
        controller.update(3)
        await controller.reconcile()
        controller.update(None)
        await controller.reconcile()
        self.assertEqual(device.state, 'Awake')

    async def test_stop_releases_accepted_sleep(self):
        device = Device()
        controller = module.Controller(module.Android(device))
        controller.update(3)
        await controller.reconcile()
        await controller.release()
        self.assertEqual(device.state, 'Awake')

    async def test_stop_releases_uncertain_inflight_sleep(self):
        device = Device()
        accepted = asyncio.Event()
        async def delayed(*args):
            result = await device(*args)
            if args == ('cmd','input','keyevent','KEYCODE_SLEEP'):
                accepted.set()
                await asyncio.Future()
            return result
        controller = module.Controller(module.Android(delayed))
        controller.update(3)
        pending = asyncio.create_task(controller.reconcile())
        await accepted.wait()
        pending.cancel()
        await asyncio.gather(pending, return_exceptions=True)
        await controller.release()
        self.assertEqual(device.state, 'Awake')

    async def test_latest_host_request_wins_during_command(self):
        device = Device()
        accepted = asyncio.Event()
        proceed = asyncio.Event()
        async def delayed(*args):
            result = await device(*args)
            if args == ('cmd','input','keyevent','KEYCODE_SLEEP'):
                accepted.set()
                await proceed.wait()
            return result
        controller = module.Controller(module.Android(delayed))
        controller.update(3)
        pending = asyncio.create_task(controller.reconcile())
        await accepted.wait()
        controller.update(0)
        proceed.set()
        await pending
        self.assertTrue(controller.changed.is_set())
        await controller.reconcile()
        self.assertEqual(device.state, 'Awake')

if __name__ == '__main__': unittest.main()
