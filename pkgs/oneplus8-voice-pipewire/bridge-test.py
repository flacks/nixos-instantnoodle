"""Exercise real transfer queues, pair teardown and target selection."""

import importlib.util
import io
import subprocess
import sys
import threading
import unittest
from concurrent.futures import Future
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

spec = importlib.util.spec_from_file_location(
    "bridge", Path(__file__).with_name("bridge.py")
)
bridge = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bridge)


class BoundaryTests(unittest.TestCase):
    def test_held_call_retains_session_but_terminated_call_does_not(self):
        for state in (
            "active",
            "held",
            "ringing-in",
            "waiting",
            "terminated",
            "unknown",
        ):
            with (
                self.subTest(state=state),
                patch.object(
                    bridge, "command", return_value=f"call.properties.state : {state}\n"
                ),
            ):
                self.assertEqual(bridge.active("/call/1"), state in ("active", "held"))

    def test_soft_mute_keeps_pcm_pacing_without_replaying_queued_speech(self):
        self.assertTrue(
            hasattr(bridge, "Microphone"),
            "Headset mute needs software silence, not a stopped DSP clock",
        )
        queue = bridge.Queue()
        microphone = bridge.Microphone(queue, muted=True)
        pcm = Mock()
        pcm.checked.side_effect = bridge.PCM.checked
        written = []

        def write(handle, buffer, frames):
            written.append(bridge.C.string_at(buffer, frames * 2))
            return frames // 2 if len(written) == 2 else frames

        pcm.api.snd_pcm_writei.side_effect = write
        buffer = (bridge.C.c_int16 * bridge.FRAMES)()
        speech = b"\x12\x34" * bridge.FRAMES
        microphone.append(speech)
        microphone.write(pcm, "playback", buffer)
        self.assertEqual(written[-1], bytes(bridge.FRAME_BYTES))
        self.assertFalse(queue.data)
        microphone.set_muted(False)
        microphone.append(speech)
        microphone.write(pcm, "playback", buffer)
        self.assertEqual(written[-1], speech)
        self.assertEqual(len(queue.data), bridge.FRAME_BYTES // 2)
        microphone.set_muted(True)
        self.assertFalse(queue.data)
        microphone.append(speech)
        microphone.write(pcm, "playback", buffer)
        self.assertEqual(written[-1], bytes(bridge.FRAME_BYTES))
        microphone.set_muted(False)
        microphone.write(pcm, "playback", buffer)
        self.assertEqual(written[-1], bytes(bridge.FRAME_BYTES))
        microphone.append(speech)
        microphone.write(pcm, "playback", buffer)
        self.assertEqual(written[-1], speech)
        self.assertEqual(microphone.muted_frames, bridge.FRAMES * 2)
        self.assertEqual(microphone.discarded_bytes, len(speech) * 2)
        self.assertEqual(microphone.underrun_frames, bridge.FRAMES)
        self.assertEqual(bytes(buffer), bytes(bridge.FRAME_BYTES))

    def test_mute_boundary_discards_partial_sample_instead_of_shifting_speech(self):
        microphone = bridge.Microphone(bridge.Queue(), muted=False)
        microphone.append(b"\x12")
        microphone.set_muted(True)
        microphone.set_muted(False)
        microphone.append(b"\x34\x56\x78")
        self.assertEqual(microphone.queue.data, b"\x56\x78")

    def test_capture_drain_preserves_next_sample_alignment(self):
        microphone = bridge.Microphone(bridge.Queue(), muted=True)
        result = {
            "pipewire_capture_bytes": 0,
            "pipewire_capture_control_discard_bytes": 0,
        }
        with patch.object(bridge.os, "read", side_effect=[b"x", BlockingIOError]):
            bridge.discard_capture(
                3, result, "pipewire_capture_control_discard_bytes", microphone
            )
        microphone.set_muted(False)
        microphone.append(b"y\x12\x34")
        self.assertEqual(microphone.queue.data, b"\x12\x34")
        self.assertEqual(result["pipewire_capture_control_discard_bytes"], 1)

    def test_soft_mute_control_acknowledges_only_after_discarding_old_capture(self):
        self.assertTrue(hasattr(bridge, "MuteControl"))
        import socket

        parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        with parent, child:
            control = bridge.MuteControl(child.detach())
            try:
                microphone = bridge.Microphone(bridge.Queue(), muted=True)
                drained = []

                def drain():
                    self.assertTrue(microphone.muted)
                    self.assertFalse(microphone.queue.data)
                    drained.append(True)

                parent.send(b'{"serial":1,"muted":false}')
                control.poll(microphone, drain)
                self.assertEqual(
                    bridge.json.loads(parent.recv(256)), {"serial": 1, "muted": False}
                )
                self.assertFalse(microphone.muted)
                microphone.append(b"voice")
                parent.send(b'{"serial":2,"muted":true}')
                control.poll(microphone, drain)
                self.assertEqual(
                    bridge.json.loads(parent.recv(256)), {"serial": 2, "muted": True}
                )
                self.assertTrue(microphone.muted)
                self.assertEqual(len(drained), 2)
                parent.send(b'{"serial":1,"muted":false}')
                with self.assertRaises(RuntimeError):
                    control.poll(microphone, drain)
                self.assertTrue(microphone.muted)
            finally:
                control.close()

    def test_soft_mute_failed_drain_cannot_acknowledge_unmute(self):
        import socket

        parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        with parent, child:
            control = bridge.MuteControl(child.detach())
            microphone = bridge.Microphone(bridge.Queue(), muted=False)
            microphone.append(b"queued speech")
            try:
                parent.send(b'{"serial":1,"muted":false}')
                with self.assertRaises(OSError):
                    control.poll(microphone, Mock(side_effect=OSError("capture lost")))
                self.assertTrue(microphone.muted)
                self.assertFalse(microphone.queue.data)
                parent.setblocking(False)
                with self.assertRaises(BlockingIOError):
                    parent.recv(256)
            finally:
                control.close()

    def test_soft_mute_control_rejects_malformed_and_closed_owner(self):
        self.assertTrue(hasattr(bridge, "MuteControl"))
        import socket

        for message in (
            b"{}",
            b'{"serial":true,"muted":false}',
            b'{"serial":1,"muted":0}',
            b"x" * 300,
            None,
        ):
            with self.subTest(message=message):
                parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
                control = bridge.MuteControl(child.detach())
                microphone = bridge.Microphone(bridge.Queue(), muted=True)
                try:
                    if message is None:
                        parent.close()
                    else:
                        parent.send(message)
                    with self.assertRaises(RuntimeError):
                        control.poll(microphone, lambda: None)
                    self.assertTrue(microphone.muted)
                finally:
                    parent.close()
                    control.close()

    def test_pending_headset_links_cannot_open_transmit(self):
        gate = Mock()
        args = SimpleNamespace(
            source="100", sink="101", qualification=False, active_call="call"
        )
        with (
            patch.object(bridge, "require_targets"),
            patch.object(bridge, "require_links", return_value=False),
            patch.object(bridge, "require_isolated_microphone") as isolated,
        ):
            self.assertFalse(bridge.check_route(args, [], True, gate, True))
            gate.open.assert_not_called()
            isolated.assert_not_called()

    def test_link_setup_waits_only_for_missing_expected_links(self):
        def node(index, serial, **props):
            return {
                "id": index,
                "type": "PipeWire:Interface:Node",
                "info": {"props": {"object.serial": serial, **props}},
            }

        graph = [node(10, "100"), node(11, "101")]
        children = [SimpleNamespace(pid=111), SimpleNamespace(pid=222)]
        with patch.object(
            bridge, "command", side_effect=lambda args: bridge.json.dumps(graph)
        ):
            self.assertFalse(bridge.require_links("100", "101", children, True))
            with self.assertRaises(RuntimeError):
                bridge.require_links("100", "101", children)
            graph.extend(
                [
                    node(
                        20,
                        "200",
                        **{
                            "node.name": "oneplus8_call_tx",
                            "application.process.id": 111,
                        },
                    ),
                    node(
                        21,
                        "201",
                        **{
                            "node.name": "oneplus8_call_rx",
                            "application.process.id": 222,
                        },
                    ),
                    {
                        "type": "PipeWire:Interface:Link",
                        "info": {
                            "props": {"link.output.node": 10, "link.input.node": 20}
                        },
                    },
                ]
            )
            peer = graph.pop(3)
            graph[-1]["info"]["props"]["link.output.node"] = 12
            with self.assertRaises(RuntimeError):
                bridge.require_links("100", "101", children, True)
            graph[-1]["info"]["props"]["link.output.node"] = 10
            self.assertFalse(bridge.require_links("100", "101", children, True))
            graph.insert(3, peer)
            self.assertFalse(bridge.require_links("100", "101", children, True))
            with self.assertRaises(RuntimeError):
                bridge.require_links("100", "101", children)
            link = {
                "type": "PipeWire:Interface:Link",
                "info": {"props": {"link.output.node": 21, "link.input.node": 11}},
            }
            graph.append(link)
            self.assertTrue(bridge.require_links("100", "101", children, True))
            self.assertTrue(bridge.require_links("100", "101", children))
            link["info"]["props"]["link.input.node"] = 12
            with self.assertRaises(RuntimeError):
                bridge.require_links("100", "101", children, True)

    def test_startup_capture_is_counted_and_discarded_in_bounded_work(self):
        result = {
            "pipewire_capture_bytes": 0,
            "pipewire_capture_startup_discard_bytes": 0,
        }
        with patch.object(
            bridge.os, "read", side_effect=[bytes(4096), bytes(4096), BlockingIOError]
        ):
            bridge.discard_capture(10, result)
        self.assertEqual(result["pipewire_capture_bytes"], 8192)
        self.assertEqual(result["pipewire_capture_startup_discard_bytes"], 8192)
        with patch.object(bridge.os, "read", return_value=bytes(4096)) as read:
            with self.assertRaises(RuntimeError):
                bridge.discard_capture(10, result)
            self.assertEqual(read.call_count, 64)

    def test_unmute_waits_for_isolated_mic_and_verified_headset_links(self):
        gate = Mock()
        args = SimpleNamespace(
            source="100",
            sink="101",
            qualification=False,
            active_call="/org/freedesktop/ModemManager1/Call/1",
        )
        with (
            patch.object(bridge, "require_targets"),
            patch.object(bridge, "active", return_value=True),
            patch.object(bridge, "require_links", return_value=True) as links,
            patch.object(bridge, "require_isolated_microphone") as isolated,
        ):
            self.assertFalse(bridge.check_route(args, [], False, gate))
            gate.open.assert_not_called()
            isolated.assert_not_called()
            links.side_effect = RuntimeError("Headset link disappeared")
            with self.assertRaises(RuntimeError):
                bridge.check_route(args, [], True, gate)
            gate.open.assert_not_called()
            links.side_effect = None
            isolated.side_effect = RuntimeError("Native microphone still active")
            with self.assertRaises(RuntimeError):
                bridge.check_route(args, [], True, gate)
            gate.open.assert_not_called()
            isolated.side_effect = None
            self.assertTrue(bridge.check_route(args, [], True, gate))
            gate.open.assert_called_once()

    def test_main_notifies_readiness_only_after_pcm_pair_links_and_transmit_gate(self):
        self.run_main_fixture(controlled=False)

    def test_main_applies_software_mute_without_changing_dsp_gate(self):
        self.assertTrue(hasattr(bridge, "MuteControl"))
        self.run_main_fixture(controlled=True)

    def test_main_control_owner_failure_closes_the_pair(self):
        self.run_main_fixture(controlled=True, control_failure=True)

    def test_owned_call_continues_past_test_limit_then_stops_with_owner(self):
        self.run_main_fixture(controlled=True, control_failure=True, serve=True)

    def test_repeated_termination_during_cleanup_preserves_close_receipt(self):
        self.run_main_fixture(
            controlled=True, control_failure=True, cleanup_signals=True
        )

    def test_termination_during_routing_stops_and_preserves_close_receipt(self):
        self.run_main_fixture(
            controlled=True, serve=True, cleanup_signals=True, routing_signal=True
        )

    def run_main_fixture(
        self,
        controlled,
        control_failure=False,
        serve=False,
        cleanup_signals=False,
        routing_signal=False,
    ):
        events = []
        pcm = Mock()
        prepared_unmuted = False
        real_signal = bridge.signal.signal
        installed = set()

        def install_signal(signum, handler):
            if cleanup_signals:
                if signum not in installed:
                    self.addCleanup(
                        real_signal, signum, bridge.signal.getsignal(signum)
                    )
                    installed.add(signum)
                real_signal(signum, handler)

        def terminate_during(stage):
            if cleanup_signals:
                events.append(("termination", stage))
                bridge.signal.raise_signal(bridge.signal.SIGTERM)

        def open_pcm(device, direction):
            nonlocal prepared_unmuted
            if direction == 1:
                prepared_unmuted = enabled
            events.append(("pcm", direction))
            return direction

        pcm.open.side_effect = open_pcm
        pcm.checked.side_effect = bridge.PCM.checked
        packets = []

        def pcm_write(handle, buffer, frames):
            packets.append(bridge.C.string_at(buffer, frames * 2))
            return frames

        pcm.api.snd_pcm_writei.side_effect = pcm_write
        pcm.api.snd_pcm_readi.return_value = -11
        # This DSP does not resume the TX request stream if the pair was
        # prepared while muted. Model the observed stalled playback pointer.
        pcm.api.snd_pcm_avail_update.side_effect = lambda handle: (
            bridge.FRAMES if prepared_unmuted else 0
        )
        pcm.api.snd_pcm_start.return_value = 0

        def close_pcm():
            terminate_during("pcm-close")
            return [{"drop": 0, "close": 0}] * 2

        pcm.close.side_effect = close_pcm
        children = [Mock(), Mock()]
        for child in children:
            child.poll.return_value = None
            child.returncode = -15
        path = Mock()
        path.resolve.return_value.parent = "/nix/store/test-kernel"
        path.read_text.return_value = "Y"
        executor = Mock()
        executor.shutdown.side_effect = lambda **kwargs: terminate_during(
            "monitor-join"
        )

        def submit(fn, *args):
            future = Future()
            try:
                future.set_result(fn(*args))
            except Exception as error:  # noqa: BLE001 - match Executor's Future contract
                future.set_exception(error)
            return future

        executor.submit.side_effect = submit
        clock = iter(value / 100 for value in range(1, 1000))
        long_call = False

        def now():
            return next(clock) + (121 if long_call else 0)

        enabled = False

        def switch(value=None):
            nonlocal enabled
            if value is not None:
                events.append(("gate", value))
                enabled = value
            return enabled

        class Receipt(io.StringIO):
            def write(self, data):
                if data.startswith("{"):
                    terminate_during("receipt")
                return super().write(data)

        output = Receipt()
        capture_available = True

        def read_capture(fd, count):
            nonlocal capture_available
            capture_available = not capture_available
            if capture_available:
                raise BlockingIOError
            return b"\x12\x34" * bridge.FRAMES

        args = [
            "bridge",
            "--kernel",
            "/nix/store/test-kernel",
            "--library",
            "fixture",
            "--source",
            "100",
            "--sink",
            "101",
            "--seconds",
            "2",
            "--active-call",
            "/org/freedesktop/ModemManager1/Call/1",
            "--unmute-transmit",
            "--ready-fd",
            "9",
        ]
        mute = Mock()
        mute_steps = []

        def poll(microphone, drain):
            nonlocal capture_available, long_call
            capture_available = True
            long_call = serve and len(mute_steps) >= 2
            # Exercise mute across live writes, including a drained unmute.
            index = len(mute_steps)
            if control_failure and index == 6:
                raise RuntimeError("Mute controller closed")
            if routing_signal and index == 6:
                terminate_during("routing")
            microphone.set_muted(True)
            drain()
            microphone.set_muted(index < 2 or 4 <= index < 6)
            mute_steps.append(microphone.muted)

        mute.poll.side_effect = poll
        if controlled:
            args += ["--control-fd", "10"]
        if serve:
            start = args.index("--seconds")
            del args[start : start + 2]
            args.append("--serve")
        with (
            patch.object(bridge, "MuteControl", return_value=mute),
            patch.object(sys, "argv", args),
            patch.object(sys, "stdout", output),
            patch.object(bridge, "Path", return_value=path),
            patch.object(bridge, "active", return_value=True),
            patch.object(bridge, "require_targets"),
            patch.object(
                bridge,
                "require_links",
                side_effect=lambda *args: events.append(("links",)) or True,
            ),
            patch.object(bridge, "require_isolated_microphone"),
            patch.object(bridge, "transmit_switch", side_effect=switch),
            patch.object(bridge, "PCM", return_value=pcm),
            patch.object(bridge, "ThreadPoolExecutor", return_value=executor),
            patch.object(bridge, "stream", side_effect=children),
            patch.object(
                bridge.os,
                "fstat",
                return_value=SimpleNamespace(st_mode=bridge.stat.S_IFIFO),
            ),
            patch.object(bridge.os, "set_blocking"),
            patch.object(bridge.os, "read", side_effect=read_capture),
            patch.object(
                bridge.os,
                "write",
                side_effect=lambda fd, data: (
                    events.append(("ready", fd, data)) or len(data)
                ),
            ),
            patch.object(bridge.os, "close"),
            patch.object(bridge.time, "monotonic", side_effect=now),
            patch.object(bridge.time, "sleep"),
            patch.object(bridge.signal, "signal", side_effect=install_signal),
        ):
            bridge.main()
        ready = events.index(("ready", 9, b"1"))
        for event in (("pcm", 1), ("pcm", 0), ("links",), ("gate", True)):
            self.assertLess(events.index(event), ready)
        self.assertLess(events.index(("gate", True)), events.index(("pcm", 1)))
        self.assertLess(events.index(("links",)), events.index(("gate", True)))
        self.assertFalse(enabled)
        result = bridge.json.loads(output.getvalue())
        if serve:
            self.assertGreater(result["seconds"], 120)
        if control_failure:
            self.assertEqual(result["phase"], "stopped")
            self.assertEqual(result["failure"], "Mute controller closed")
            self.assertFalse(result["transfers_passed"])
        if routing_signal:
            self.assertEqual(result["phase"], "stopped")
            self.assertEqual(result["error_type"], "InterruptedError")
            self.assertFalse(result["transfers_passed"])
            self.assertEqual(len(mute_steps), 7)  # Stops before another transfer loop.
        pcm.close.assert_called_once()
        if cleanup_signals:
            self.assertEqual(
                [event for event in events if event[0] == "termination"],
                ([("termination", "routing")] if routing_signal else [])
                + [
                    ("termination", "monitor-join"),
                    ("termination", "pcm-close"),
                    ("termination", "receipt"),
                ],
            )
            self.assertEqual(len(output.getvalue().splitlines()), 1)
            self.assertEqual(result["close_results"], [{"drop": 0, "close": 0}] * 2)
            for child in children:
                child.terminate.assert_called_once()
                child.wait.assert_called_once()
        self.assertTrue(result["route_ready"])
        self.assertGreater(result["pipewire_capture_startup_discard_bytes"], 0)
        self.assertTrue(result["transmit_gate_restored"])
        self.assertTrue(result["buffers_discarded"])
        if controlled:
            self.assertTrue(mute_steps)
            self.assertIn(False, mute_steps)
            self.assertGreater(result["software_muted_frames"], 0)
            self.assertGreater(result["pipewire_capture_control_discard_bytes"], 0)
            self.assertGreater(result["pipewire_capture_muted_discard_bytes"], 0)
            self.assertTrue(any(any(packet) for packet in packets))
            mute.close.assert_called_once()
            self.assertEqual(
                [e for e in events if e[0] == "gate"], [("gate", True), ("gate", False)]
            )
        else:
            mute.poll.assert_not_called()

    def test_cancelled_worker_cannot_open_transmit_after_shutdown_starts(self):
        entered, release = threading.Event(), threading.Event()
        writes = []

        def read():
            entered.set()
            self.assertTrue(release.wait(2))
            return False

        gate = bridge.TransmitGate(read, writes.append)
        self.assertTrue(hasattr(gate, "cancel"))
        worker = threading.Thread(target=gate.open)
        worker.start()
        self.assertTrue(entered.wait(2))
        gate.cancel()
        release.set()
        worker.join(2)
        self.assertFalse(worker.is_alive())
        self.assertFalse(writes)
        self.assertTrue(gate.restore())

    def test_transmit_gate_restores_the_initial_mute(self):
        self.assertTrue(
            hasattr(bridge, "TransmitGate"),
            "A selected Bluetooth route must explicitly own the modem TX gate",
        )
        enabled = False
        writes = []

        def read():
            return enabled

        def write(value):
            nonlocal enabled
            writes.append(value)
            enabled = value

        gate = bridge.TransmitGate(read, write)
        gate.open()
        self.assertTrue(enabled)
        self.assertTrue(gate.restore())
        self.assertFalse(enabled)
        self.assertEqual(writes, [True, False])
        self.assertTrue(gate.restore())
        self.assertEqual(writes, [True, False])

    def test_transmit_gate_accepted_write_with_lost_reply_can_be_restored(self):
        enabled = False

        def read():
            return enabled

        def write(value):
            nonlocal enabled
            enabled = value
            if value:
                raise OSError("Mixer reply lost")

        gate = bridge.TransmitGate(read, write)
        with self.assertRaises(OSError):
            gate.open()
        self.assertTrue(enabled)
        self.assertTrue(gate.restore())
        self.assertFalse(enabled)

    def test_transmit_gate_preserves_external_mute(self):
        enabled = False
        writes = []

        def read():
            return enabled

        def write(value):
            nonlocal enabled
            enabled = value
            writes.append(value)

        gate = bridge.TransmitGate(read, write)
        gate.open()
        enabled = False  # Calls or Sound intentionally muted the call.
        gate.open()  # Periodic route checks must never undo that mute.
        self.assertTrue(gate.restore())
        self.assertFalse(enabled)
        self.assertEqual(writes, [True])

    def test_mixer_switch_uses_raw_control_without_rewriting_receive_volume(self):
        self.assertTrue(hasattr(bridge, "transmit_switch"))
        with patch.object(bridge, "command", return_value="  : values=on\n") as run:
            self.assertTrue(bridge.transmit_switch(True))
        self.assertEqual(
            run.call_args.args[0],
            [
                "amixer",
                "-c",
                "OnePlus8",
                "cset",
                "name=VoiceMMode1 Capture Switch",
                "1",
            ],
        )
        with patch.object(bridge, "command", return_value="  : values=off\n") as run:
            self.assertFalse(bridge.transmit_switch())
        self.assertEqual(run.call_args.args[0][3], "cget")
        with (
            patch.object(bridge, "command", return_value="  : values=on,off\n"),
            self.assertRaises(RuntimeError),
        ):
            bridge.transmit_switch()

    def test_failed_gate_restore_still_closes_both_pcm_and_pipewire_peers(self):
        self.assertTrue(hasattr(bridge, "cleanup_route"))
        pcm, gate = Mock(), Mock()
        gate.restore.side_effect = OSError("Control disappeared")
        pcm.close.return_value = [{"drop": 0, "close": 0}] * 2
        order = []
        gate.restore.side_effect = lambda: (
            order.append("gate")
            or (_ for _ in ()).throw(OSError("Control disappeared"))
        )
        pcm.close.side_effect = lambda: (
            order.append("pcm") or [{"drop": 0, "close": 0}] * 2
        )
        with patch.object(
            bridge,
            "stop_streams",
            side_effect=lambda children: order.append("pw") or [],
        ):
            result = bridge.cleanup_route(pcm, [], gate)
        self.assertEqual(order, ["gate", "pcm", "pw"])
        self.assertFalse(result["transmit_gate_restored"])
        self.assertEqual(result["gate_restore_error"], "OSError")
        self.assertEqual(len(result["close_results"]), 2)

    def test_main_rejects_monitor_failure_at_deadline(self):
        future = Mock()
        future.done.return_value = True
        future.result.side_effect = RuntimeError("Late route failure")
        executor = Mock()
        initial = Future()
        initial.set_result(True)
        executor.submit.side_effect = [initial, future]
        pcm = Mock()
        pcm.checked.side_effect = bridge.PCM.checked
        pcm.api.snd_pcm_writei.return_value = bridge.FRAMES
        pcm.api.snd_pcm_readi.return_value = -11
        pcm.api.snd_pcm_avail_update.return_value = bridge.FRAMES
        pcm.api.snd_pcm_start.return_value = 0
        pcm.close.return_value = [{"drop": 0, "close": 0}] * 2
        children = [Mock(), Mock()]
        for child in children:
            child.poll.return_value = None
            child.returncode = -15
        path = Mock()
        path.resolve.return_value.parent = "/nix/store/test-kernel"
        path.read_text.return_value = "Y"
        output = io.StringIO()
        arguments = [
            "bridge",
            "--kernel",
            "/nix/store/test-kernel",
            "--library",
            "fixture",
            "--source",
            "100",
            "--sink",
            "101",
            "--seconds",
            "1",
            "--active-call",
            "/org/freedesktop/ModemManager1/Call/1",
        ]
        with (
            patch.object(sys, "argv", arguments),
            patch.object(bridge, "Path", return_value=path),
            patch.object(bridge, "active", return_value=True),
            patch.object(bridge, "require_targets"),
            patch.object(bridge, "PCM", return_value=pcm),
            patch.object(bridge, "ThreadPoolExecutor", return_value=executor),
            patch.object(bridge, "stream", side_effect=children),
            patch.object(bridge.os, "set_blocking"),
            patch.object(bridge.os, "write", return_value=5120),
            patch.object(bridge.os, "read", side_effect=BlockingIOError),
            patch.object(
                bridge.time, "monotonic", side_effect=[0.01] * 16 + [2.01] * 20
            ),
            patch.object(bridge.time, "sleep"),
            patch.object(bridge.signal, "signal"),
            patch.object(sys, "stdout", output),
        ):
            self.assertEqual(bridge.main(), 1)
        result = bridge.json.loads(output.getvalue())
        self.assertEqual(result["failure"], "Late route failure")
        self.assertFalse(result["transfers_passed"])
        pcm.close.assert_called_once()
        for child in children:
            child.terminate.assert_called_once()

    def test_success_requires_real_transfers_and_links(self):
        result = {
            "phase": "measured",
            "seconds": 5,
            "route_ready_after_seconds": 0,
            "playback_frames_at_ready": 0,
            "underrun_frames_at_ready": 0,
            "links_checked": 3,
            "playback_frames": 0,
            "silence_frames": 0,
            "capture_frames": 0,
            "pipewire_capture_bytes": 0,
            "pipewire_capture_startup_discard_bytes": 0,
            "pipewire_playback_bytes": 0,
        }
        self.assertFalse(bridge.transfers_passed(result, True))
        result.update(playback_frames=80000, pipewire_capture_bytes=160000)
        self.assertTrue(bridge.transfers_passed(result, True))
        self.assertFalse(bridge.transfers_passed(result, False))
        result.update(capture_frames=80000, pipewire_playback_bytes=160000)
        self.assertTrue(bridge.transfers_passed(result, False))
        result["silence_frames"] = 80000
        self.assertFalse(bridge.transfers_passed(result, False))
        result["silence_frames"] = 0
        result["links_checked"] = 0
        self.assertFalse(bridge.transfers_passed(result, False))

    def test_transmit_qualification_excludes_discarded_startup_capture(self):
        result = {
            "phase": "measured",
            "seconds": 5,
            "route_ready_after_seconds": 1,
            "playback_frames_at_ready": 16000,
            "underrun_frames_at_ready": 16000,
            "links_checked": 4,
            "playback_frames": 80000,
            "silence_frames": 16000,
            "capture_frames": 80000,
            "pipewire_capture_bytes": 160000,
            "pipewire_capture_startup_discard_bytes": 32000,
            "pipewire_playback_bytes": 160000,
        }
        self.assertTrue(bridge.transfers_passed(result, False))
        result["pipewire_capture_bytes"] = 128000
        self.assertFalse(bridge.transfers_passed(result, False))
        result["pipewire_capture_bytes"] = 160000
        result["playback_frames"] = 64000
        self.assertFalse(bridge.transfers_passed(result, False))
        result["route_ready_after_seconds"] = 5
        self.assertFalse(bridge.transfers_passed(result, False))
        result.pop("route_ready_after_seconds")
        self.assertFalse(bridge.transfers_passed(result, False))

    def test_controlled_startup_silence_cannot_hide_slow_transmit(self):
        result = {
            "phase": "measured",
            "seconds": 5,
            "route_ready_after_seconds": 1,
            "links_checked": 4,
            "playback_frames": 80000,
            "silence_frames": 0,
            "playback_frames_at_ready": 16000,
            "underrun_frames_at_ready": 0,
            "capture_frames": 80000,
            "pipewire_capture_bytes": 160000,
            "pipewire_capture_startup_discard_bytes": 32000,
            "pipewire_playback_bytes": 160000,
        }
        self.assertTrue(bridge.transfers_passed(result, False))
        result["playback_frames"] = 64000
        self.assertFalse(bridge.transfers_passed(result, False))

    def test_short_io_preserves_sample_order(self):
        queue = bridge.Queue()
        samples = bytes(range(256)) * 3
        queue.append(samples[:319])
        queue.append(samples[319:])
        received = bytearray()
        for count in (1, 319, 127, 321):
            received.extend(queue.data[:count])
            queue.consume(count)
        self.assertEqual(received, samples)
        self.assertEqual(queue.data, b"")

    def test_overflow_fails_without_discarding_pending_samples(self):
        queue = bridge.Queue()
        queue.append(b"x" * bridge.MAX_QUEUE)
        with self.assertRaises(RuntimeError):
            queue.append(b"y")
        self.assertEqual(queue.data, b"x" * bridge.MAX_QUEUE)
        queue.clear()
        self.assertEqual(queue.data, b"")

    def test_pcm_pair_closes_even_if_first_drop_fails(self):
        pcm = bridge.PCM.__new__(bridge.PCM)
        pcm.handles = ["capture", "playback"]
        pcm.api = Mock()
        pcm.api.snd_pcm_drop.side_effect = [-5, 0]
        pcm.api.snd_pcm_close.return_value = 0
        self.assertEqual(
            pcm.close(), [{"drop": -5, "close": 0}, {"drop": 0, "close": 0}]
        )
        self.assertEqual(pcm.api.snd_pcm_close.call_args_list[0].args, ("playback",))
        self.assertEqual(pcm.api.snd_pcm_close.call_args_list[1].args, ("capture",))
        self.assertFalse(pcm.handles)

    def test_hung_stream_does_not_prevent_peer_stop(self):
        capture, playback = Mock(), Mock()
        for child in (capture, playback):
            child.poll.return_value = None
            child.returncode = -15
        capture.wait.side_effect = [subprocess.TimeoutExpired("pw-cat", 3), -9]
        self.assertEqual(bridge.stop_streams([capture, playback]), [-15, -15])
        capture.kill.assert_called_once()
        playback.terminate.assert_called_once()
        playback.wait.assert_called_once_with(timeout=3)

    def test_headset_pair_must_have_same_device(self):
        graph = {
            "100": {
                "media.class": "Audio/Source",
                "device.api": "bluez5",
                "device.id": 4,
            },
            "101": {
                "media.class": "Audio/Sink",
                "device.api": "bluez5",
                "device.id": 4,
            },
        }
        with patch.object(bridge, "nodes", return_value=graph):
            bridge.require_targets("100", "101", False)
            del graph["100"]["device.api"]
            bridge.require_targets("100", "101", False)
            graph["101"]["device.id"] = 5
            with self.assertRaises(RuntimeError):
                bridge.require_targets("100", "101", False)
            graph["101"]["device.id"] = 4
            graph["100"]["device.api"] = "alsa"
            with self.assertRaises(RuntimeError):
                bridge.require_targets("100", "101", False)

    def test_explicit_targets_cannot_fall_back_to_phone(self):
        with patch.object(bridge.subprocess, "Popen") as spawn:
            bridge.stream("123", True, False)
        arguments = spawn.call_args.args[0]
        self.assertEqual(arguments[arguments.index("--target") + 1], "123")
        properties = bridge.json.loads(arguments[arguments.index("--properties") + 1])
        self.assertTrue(properties["node.dont-reconnect"])
        self.assertTrue(properties["node.dont-fallback"])
        self.assertTrue(properties["node.dont-move"])
        self.assertFalse(properties["stream.capture.sink"])


if __name__ == "__main__":
    unittest.main()
