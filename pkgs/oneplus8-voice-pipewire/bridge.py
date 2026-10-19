"""Paired modem PCM/PipeWire transfer with an explicit owner. No samples saved."""

import argparse
import ctypes as C
import json
import os
import re
import signal
import socket
import stat
import subprocess
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

RATE = 16000
FRAMES = 320
FRAME_BYTES = FRAMES * 2
MAX_QUEUE = RATE * 2 // 4


class TransmitGate:
    """Temporarily enable DSP transmit, preserving a later external mute."""

    def __init__(self, read, write):
        self.read, self.write = read, write
        self.changed = False
        self.opened = False
        self.cancelled = threading.Event()
        self.write_lock = threading.Lock()

    def cancel(self):
        self.cancelled.set()

    def open(self):
        if self.opened or self.cancelled.is_set():
            return
        self.opened = True
        if self.read():
            return
        with self.write_lock:
            if self.cancelled.is_set():
                return
            self.changed = True
            self.write(True)
            if not self.read():
                raise RuntimeError("Modem transmit remained muted")

    def restore(self):
        if self.changed:
            if self.read():
                self.write(False)
                if self.read():
                    raise RuntimeError("Modem transmit mute was not restored")
            self.changed = False
        return True


class Queue:
    """Keep partial transfers in order and stop rather than grow latency."""

    def __init__(self):
        self.data = bytearray()

    def append(self, data):
        if len(self.data) + len(data) > MAX_QUEUE:
            raise RuntimeError("Audio queue exceeded 250 ms")
        self.data.extend(data)

    def consume(self, count):
        if not 0 <= count <= len(self.data):
            raise RuntimeError("Invalid transfer count")
        self.data[:count] = b"\0" * count
        del self.data[:count]

    def clear(self):
        self.consume(len(self.data))


class Microphone:
    """Mute headset samples without stopping the shared DSP transport clock."""

    def __init__(self, queue, muted):
        self.queue = queue
        self.muted = muted
        self.muted_frames = 0
        self.underrun_frames = 0
        self.discarded_bytes = 0
        self.capture_bytes = 0
        self.align = True

    def set_muted(self, muted):
        # Even an idempotent request is a fresh sample boundary.
        self.queue.clear()
        self.muted = muted
        self.align = True

    def discard(self, data):
        self.capture_bytes += len(data)

    def append(self, data):
        offset = self.capture_bytes % 2
        self.capture_bytes += len(data)
        if self.muted:
            self.discarded_bytes += len(data)
        else:
            if self.align and offset:
                # Never join the second byte of discarded S16 speech to the
                # first byte of a fresh sample after an odd-sized pipe read.
                data = data[1:]
            if data:
                self.align = False
            self.queue.append(data)

    def write(self, pcm, playback, buffer):
        queued = not self.muted and len(self.queue.data) >= FRAME_BYTES
        try:
            if queued:
                C.memmove(buffer, bytes(self.queue.data[:FRAME_BYTES]), FRAME_BYTES)
            else:
                C.memset(buffer, 0, C.sizeof(buffer))
            count = pcm.checked(pcm.api.snd_pcm_writei(playback, buffer, FRAMES))
            if queued:
                self.queue.consume(count * 2)
            elif self.muted:
                self.muted_frames += count
            else:
                self.underrun_frames += count
            return count
        finally:
            C.memset(buffer, 0, C.sizeof(buffer))


class MuteControl:
    """One private inherited packet socket, handled only by the PCM loop."""

    def __init__(self, fd):
        self.socket = socket.socket(fileno=fd)
        try:
            if (
                self.socket.family != socket.AF_UNIX
                or self.socket.type != socket.SOCK_SEQPACKET
                or self.socket.getsockname()
                or self.socket.getpeername()
            ):
                raise RuntimeError("Mute control requires an anonymous packet socket")
            self.socket.setblocking(False)
        except Exception:
            self.socket.close()
            raise
        self.serial = 0

    def poll(self, microphone, drain):
        try:
            data, _, flags, _ = self.socket.recvmsg(256)
        except BlockingIOError:
            return
        if not data or flags & socket.MSG_TRUNC:
            raise RuntimeError("Mute controller closed or sent an oversized request")
        try:
            request = json.loads(data)
        except (ValueError, UnicodeError):
            raise RuntimeError("Invalid mute request") from None
        if (
            not isinstance(request, dict)
            or set(request) != {"serial", "muted"}
            or type(request["serial"]) is not int
            or not self.serial < request["serial"] < 2**64
            or type(request["muted"]) is not bool
        ):
            raise RuntimeError("Invalid or stale mute request")
        microphone.set_muted(True)
        drain()
        microphone.set_muted(request["muted"])
        self.serial = request["serial"]
        # This acknowledges the application boundary. Previously submitted
        # DSP/network audio may still drain; it does not claim remote silence.
        self.socket.send(json.dumps(request).encode())

    def close(self):
        self.socket.close()


class PCM:
    def __init__(self, library):
        self.api = C.CDLL(library)
        self.handles = []
        handle = C.c_void_p
        self.api.snd_pcm_open.argtypes = [
            C.POINTER(handle),
            C.c_char_p,
            C.c_int,
            C.c_int,
        ]
        self.api.snd_pcm_set_params.argtypes = [
            handle,
            C.c_int,
            C.c_int,
            C.c_uint,
            C.c_uint,
            C.c_int,
            C.c_uint,
        ]
        for name in (
            "snd_pcm_prepare",
            "snd_pcm_start",
            "snd_pcm_drop",
            "snd_pcm_close",
        ):
            getattr(self.api, name).argtypes = [handle]
        for name in ("snd_pcm_readi", "snd_pcm_writei"):
            operation = getattr(self.api, name)
            operation.argtypes = [handle, C.c_void_p, C.c_ulong]
            operation.restype = C.c_long
        self.api.snd_pcm_avail_update.argtypes = [handle]
        self.api.snd_pcm_avail_update.restype = C.c_long

    @staticmethod
    def checked(code):
        if code < 0:
            raise RuntimeError("PCM operation failed: " + str(code))
        return code

    def open(self, device, direction, rate=RATE, latency=160000):
        handle = C.c_void_p()
        self.checked(
            self.api.snd_pcm_open(C.byref(handle), device.encode(), direction, 1)
        )
        self.handles.append(handle)
        # S16_LE, RW_INTERLEAVED, mono; PipeWire owns resampling.
        self.checked(self.api.snd_pcm_set_params(handle, 2, 3, 1, rate, 0, latency))
        self.checked(self.api.snd_pcm_prepare(handle))
        return handle

    def close(self):
        results = []
        # Always close the peer, including after a failed first stop/close.
        for handle in reversed(self.handles):
            results.append(
                {
                    "drop": self.api.snd_pcm_drop(handle),
                    "close": self.api.snd_pcm_close(handle),
                }
            )
        self.handles.clear()
        return results


def command(argv):
    return subprocess.check_output(argv, text=True, timeout=5)


def transmit_switch(enabled=None):
    # Raw cset changes only TX mute. The shared simple mixer also writes RX
    # volume, so do not use sset for this gate.
    argv = [
        "amixer",
        "-c",
        "OnePlus8",
        "cget" if enabled is None else "cset",
        "name=VoiceMMode1 Capture Switch",
    ]
    if enabled is not None:
        argv.append("1" if enabled else "0")
    values = re.findall(r"^\s*: values=(on|off)\s*$", command(argv), re.MULTILINE)
    if len(values) != 1:
        raise RuntimeError("Cannot read modem transmit mute")
    return values[0] == "on"


def require_isolated_microphone():
    value = command(["amixer", "-c", "OnePlus8", "cget", "name=TX DMIC MUX0"])
    if re.findall(r"^\s*: values=(.*)$", value, re.MULTILINE) != ["0"]:
        raise RuntimeError("Isolate the phone microphone before headset transmit")


def active(call):
    # Hold preserves the connected call's PCM lease, route and mute intent.
    output = command(["mmcli", "-o", call, "-K"])
    return bool(
        re.search(
            r"^call.properties.state\s*:\s*(?:active|held)\s*$", output, re.MULTILINE
        )
    )


def nodes():
    return {
        str(obj["info"]["props"]["object.serial"]): obj["info"]["props"]
        for obj in json.loads(command(["pw-dump"]))
        if obj["type"] == "PipeWire:Interface:Node"
    }


def require_targets(source, sink, qualification):
    graph = nodes()
    incoming, outgoing = graph[source], graph[sink]
    if qualification:
        if (
            incoming.get("node.name") != "oneplus8_pcm_test_tx"
            or outgoing.get("node.name") != "oneplus8_pcm_test_rx"
        ):
            raise RuntimeError("Unexpected qualification targets")
        if any(
            node.get("media.class") != "Audio/Sink" for node in (incoming, outgoing)
        ):
            raise RuntimeError("Qualification targets must be null sinks")
    else:
        if (
            incoming.get("media.class") != "Audio/Source"
            or outgoing.get("media.class") != "Audio/Sink"
        ):
            raise RuntimeError("A duplex headset is required")
        # WirePlumber's input loopback retains device.id but may omit
        # device.api. Its peer must identify the shared BlueZ device.
        if outgoing.get("device.api") != "bluez5" or incoming.get("device.api") not in (
            None,
            "bluez5",
        ):
            raise RuntimeError(
                "Only an explicitly selected Bluetooth headset is allowed"
            )
        if not incoming.get("device.id") or incoming["device.id"] != outgoing.get(
            "device.id"
        ):
            raise RuntimeError("Headset directions belong to different devices")


def transfers_passed(result, local):
    seconds = result.get("seconds", 0)
    ready_after = result.get("route_ready_after_seconds")
    if (
        seconds <= 0
        or ready_after is None
        or not 0 <= ready_after < seconds
        or result.get("phase") != "measured"
        or not result.get("links_checked")
        or "playback_frames_at_ready" not in result
        or "underrun_frames_at_ready" not in result
    ):
        return False
    transmit_seconds = seconds - ready_after
    transmitted = (
        result["playback_frames"]
        - result["playback_frames_at_ready"]
        - (result["silence_frames"] - result["underrun_frames_at_ready"])
    )
    if not 0.85 * RATE <= transmitted / transmit_seconds <= 1.15 * RATE:
        return False
    captured = (
        result["pipewire_capture_bytes"]
        - result["pipewire_capture_startup_discard_bytes"]
    )
    if not 0.85 * RATE <= captured / 2 / transmit_seconds <= 1.15 * RATE:
        return False
    return local or all(
        0.85 * RATE <= value / seconds <= 1.15 * RATE
        for value in (result["capture_frames"], result["pipewire_playback_bytes"] / 2)
    )


def require_links(source, sink, children, allow_pending=False):
    graph = json.loads(command(["pw-dump"]))
    clients = {
        obj["id"]: obj["info"]["props"]
        for obj in graph
        if obj["type"] == "PipeWire:Interface:Client"
    }
    serials, streams = {}, {}
    for obj in graph:
        if obj["type"] != "PipeWire:Interface:Node":
            continue
        props = obj["info"]["props"]
        serials[str(props["object.serial"])] = obj["id"]
        client = clients.get(int(props.get("client.id", -1)), {})
        pid = props.get("application.process.id", client.get("application.process.id"))
        for name, child in zip(("oneplus8_call_tx", "oneplus8_call_rx"), children):
            if props.get("node.name") == name and str(pid) == str(child.pid):
                if name in streams:
                    raise RuntimeError("Duplicate call stream")
                streams[name] = obj["id"]
    links = set()
    for obj in graph:
        if obj["type"] == "PipeWire:Interface:Link":
            props = obj["info"]["props"]
            links.add((int(props["link.output.node"]), int(props["link.input.node"])))
    expected = set()
    if "oneplus8_call_tx" in streams:
        expected.add((serials[source], streams["oneplus8_call_tx"]))
    if "oneplus8_call_rx" in streams:
        expected.add((streams["oneplus8_call_rx"], serials[sink]))
    related = {pair for pair in links if any(node in streams.values() for node in pair)}
    if related - expected:
        raise RuntimeError("Call streams are not exclusively linked to their targets")
    if len(streams) != 2 or related != expected:
        if allow_pending:
            return False
        raise RuntimeError("A call stream or expected link disappeared")
    return True


def stream(target, capture, qualification):
    properties = {
        "node.name": "oneplus8_call_tx" if capture else "oneplus8_call_rx",
        "node.dont-reconnect": True,
        "node.dont-fallback": True,
        "node.dont-move": True,
        "node.want-driver": True,
        "stream.capture.sink": bool(capture and qualification),
    }
    return subprocess.Popen(
        [
            "stdbuf",
            "--input=0",
            "--output=0",
            "pw-cat",
            "--record" if capture else "--playback",
            "--raw",
            "--rate",
            str(RATE),
            "--channels",
            "1",
            "--channel-map",
            "MONO",
            "--format",
            "s16",
            "--latency",
            "20ms",
            "--media-role",
            "Communication",
            "--target",
            target,
            "--properties",
            json.dumps(properties),
            "-",
        ],
        stdin=subprocess.DEVNULL if capture else subprocess.PIPE,
        stdout=subprocess.PIPE if capture else subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        bufsize=0,
    )


def check_route(args, children, check_links, gate=None, allow_pending=False):
    require_targets(args.source, args.sink, args.qualification)
    if check_links and not require_links(
        args.source, args.sink, children, allow_pending
    ):
        return False
    if args.active_call and not active(args.active_call):
        raise RuntimeError("Call ended")
    if check_links and gate:
        require_isolated_microphone()
        gate.open()
    return check_links


def stop_streams(children):
    for child in children:
        if child.poll() is None:
            child.terminate()
    results = []
    for child in children:
        try:
            child.wait(timeout=3)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait(timeout=3)
        results.append(child.returncode)
        for pipe in (child.stdin, child.stdout):
            if pipe:
                pipe.close()
    return results


def cleanup_route(pcm, children, gate):
    result = {"transmit_gate_restored": True}
    try:
        if gate:
            result["transmit_gate_restored"] = gate.restore()
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        result["transmit_gate_restored"] = False
        result["gate_restore_error"] = type(error).__name__
    # Restore an initially muted DSP before removing its TX injection tap.
    # A failed mixer cleanup must still release the entire paired stream.
    try:
        result["close_results"] = pcm.close()
    finally:
        result["stream_exits"] = stop_streams(children)
    return result


def discard_capture(
    fd, result, counter="pipewire_capture_startup_discard_bytes", microphone=None
):
    # Bound work even if a broken producer never lets its pipe drain.
    for _ in range(64):
        try:
            data = os.read(fd, 4096)
        except BlockingIOError:
            return
        if not data:
            raise RuntimeError("Headset capture closed")
        result["pipewire_capture_bytes"] += len(data)
        result[counter] += len(data)
        if microphone:
            microphone.discard(data)
    raise RuntimeError("Headset startup capture did not drain")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", required=True)
    parser.add_argument("--library", required=True)
    parser.add_argument("--source", default=os.environ.get("ONEPLUS8_PCM_SOURCE"))
    parser.add_argument("--sink", default=os.environ.get("ONEPLUS8_PCM_SINK"))
    parser.add_argument("--active-call")
    parser.add_argument("--qualification", action="store_true")
    parser.add_argument("--local-session", action="store_true")
    duration = parser.add_mutually_exclusive_group()
    duration.add_argument("--seconds", type=float)
    duration.add_argument("--serve", action="store_true")
    parser.add_argument("--unmute-transmit", action="store_true")
    parser.add_argument("--ready-fd", type=int)
    parser.add_argument("--control-fd", type=int)
    args = parser.parse_args()
    if args.seconds is None:
        args.seconds = 5
    if not 1 <= args.seconds <= 120 or not all(
        target and re.fullmatch(r"[1-9][0-9]*", target)
        for target in (args.source, args.sink)
    ):
        parser.error("Use node serials and a bounded interval")
    if args.local_session:
        if not args.qualification or args.active_call:
            parser.error("Local sessions are restricted to qualification null sinks")
    elif not args.active_call or not re.fullmatch(
        r"/org/freedesktop/ModemManager1/Call/[0-9]+", args.active_call
    ):
        parser.error("An active call is required")
    if args.unmute_transmit and (args.qualification or args.local_session):
        parser.error("Transmit unmute requires an explicitly selected headset call")
    if args.ready_fd is not None and (
        args.ready_fd < 3 or not stat.S_ISFIFO(os.fstat(args.ready_fd).st_mode)
    ):
        parser.error("Readiness requires an inherited pipe")
    if args.control_fd is not None and (
        args.control_fd < 3
        or args.control_fd == args.ready_fd
        or not (args.unmute_transmit or args.local_session)
    ):
        parser.error("Software mute requires a separate owner socket and paced TX")
    if args.serve and (args.control_fd is None or args.qualification):
        parser.error("Call lifetime requires an inherited owner and a real modem call")
    if str(Path("/run/booted-system/kernel").resolve().parent) != args.kernel:
        raise RuntimeError("Booted kernel changed")
    if Path("/sys/module/oneplus8_voice_pcm/parameters/arm").read_text().strip() != "Y":
        raise RuntimeError("Qualified PCM endpoint is unavailable")
    if args.active_call and not active(args.active_call):
        raise RuntimeError("Call is not active")
    require_targets(args.source, args.sink, args.qualification)
    pcm = PCM(args.library)
    gate = (
        TransmitGate(transmit_switch, transmit_switch) if args.unmute_transmit else None
    )
    ready = False
    children = []
    tx_queue, rx_queue = Queue(), Queue()
    microphone = Microphone(tx_queue, muted=args.control_fd is not None)
    control = None
    tx = (C.c_int16 * FRAMES)()
    rx = (C.c_int16 * FRAMES)()
    result = {
        "audio_saved": False,
        "phase": "starting",
        "capture_frames": 0,
        "playback_frames": 0,
        "pipewire_capture_bytes": 0,
        "pipewire_capture_startup_discard_bytes": 0,
        "pipewire_capture_control_discard_bytes": 0,
        "pipewire_playback_bytes": 0,
        "pipewire_playback_prefill_bytes": 0,
        "silence_frames": 0,
        "links_checked": 0,
    }
    stop_requested = False

    def request_stop(signum, frame):
        nonlocal stop_requested
        # Hangup can already be draining the pair when its owner sends TERM.
        # A signal must never unwind cleanup or suppress its close receipt.
        stop_requested = True

    def check_stop():
        if stop_requested:
            raise InterruptedError("Paired route interrupted")

    signal.signal(signal.SIGTERM, request_stop)
    signal.signal(signal.SIGINT, request_stop)
    started = None
    monitor = ThreadPoolExecutor(max_workers=1)
    check = None
    check_started = None
    try:
        check_stop()
        if args.control_fd is not None:
            control = MuteControl(args.control_fd)
        children.append(stream(args.source, True, args.qualification))
        children.append(stream(args.sink, False, args.qualification))
        source_fd, sink_fd = children[0].stdout.fileno(), children[1].stdin.fileno()
        os.set_blocking(source_fd, False)
        os.set_blocking(sink_fd, False)
        # Publish the playback node before creating the modem pair. This silent
        # pipe prefill is separate from actual modem RX transfer accounting.
        result["pipewire_playback_prefill_bytes"] = os.write(
            sink_fd, bytes(FRAME_BYTES * 8)
        )
        deadline = time.monotonic() + 8
        next_setup_check = 0
        while True:
            check_stop()
            if time.monotonic() > deadline:
                raise RuntimeError("Headset links did not become ready")
            if any(child.poll() is not None for child in children):
                raise RuntimeError("A PipeWire stream exited")
            discard_capture(source_fd, result, microphone=microphone)
            if check is not None and check.done():
                linked = check.result()
                check = None
                check_stop()
                if linked:
                    result["links_checked"] += 1
                    break
                next_setup_check = time.monotonic() + 0.05
            if check is None and time.monotonic() >= next_setup_check:
                check = monitor.submit(check_route, args, children, True, gate, True)
            time.sleep(0.001)
        # Verify links and microphone isolation before enabling the explicitly
        # requested gate. Gate ordering alone does not establish TX pacing;
        # qualification must observe real DSP buffer completion below.
        check_stop()
        if args.local_session:
            paths = re.findall(
                r"^(\d+)-(\d+): VoiceMMode1 .*playback 1 : capture 1$",
                Path("/proc/asound/pcm").read_text(),
                re.MULTILINE,
            )
            if len(paths) != 1:
                raise RuntimeError("Hostless PCM is ambiguous")
            device = "hw:" + ",".join(paths[0])
            pcm.open(device, 1, 8000, 500000)
            pcm.open(device, 0, 8000, 500000)
        capture = pcm.open("hw:Q6Voice,0", 1)
        playback = pcm.open("hw:Q6Voice,0", 0)
        prefill = 0
        for _ in range(16):
            count = pcm.api.snd_pcm_writei(playback, tx, FRAMES)
            if count == -11:
                break
            prefill += pcm.checked(count)
        pcm.checked(pcm.api.snd_pcm_start(capture))
        discard_capture(source_fd, result, microphone=microphone)
        started = time.monotonic()
        next_check = started
        result["phase"] = "routing"
        while (
            args.serve
            or time.monotonic() - started < args.seconds
            or (check and not check.done())
        ):
            check_stop()
            if (not args.serve and time.monotonic() - started > args.seconds + 8) or (
                check
                and not check.done()
                and check_started is not None
                and time.monotonic() - check_started > 8
            ):
                raise RuntimeError("Route inspection stalled")
            if any(child.poll() is not None for child in children):
                raise RuntimeError("A PipeWire stream exited")
            if check and check.done():
                linked = check.result()
                result["links_checked"] += int(linked)
                check = None
                check_stop()
                if linked and not ready:
                    result["route_ready_after_seconds"] = round(
                        time.monotonic() - started, 3
                    )
                    result["playback_frames_at_ready"] = result["playback_frames"]
                    result["underrun_frames_at_ready"] = microphone.underrun_frames
                    if args.ready_fd is not None:
                        os.write(args.ready_fd, b"1")
                        os.close(args.ready_fd)
                        args.ready_fd = None
                    ready = True
                    result["route_ready"] = True
            if (
                check is None
                and time.monotonic() >= next_check
                and (args.serve or time.monotonic() - started < args.seconds)
            ):
                # D-Bus and graph inspection must never block PCM service.
                check = monitor.submit(check_route, args, children, True, gate)
                check_started = time.monotonic()
                next_check = time.monotonic() + 1
            if control and ready:
                control.poll(
                    microphone,
                    lambda: discard_capture(
                        source_fd,
                        result,
                        "pipewire_capture_control_discard_bytes",
                        microphone,
                    ),
                )
            try:
                data = os.read(source_fd, 4096)
                if not data:
                    raise RuntimeError("Headset capture closed")
                result["pipewire_capture_bytes"] += len(data)
                if ready:
                    microphone.append(data)
                else:
                    # TX can remain paused while the DSP gate is muted during
                    # link setup. Drain capture without retaining early speech;
                    # only current samples enter the pair after readiness.
                    result["pipewire_capture_startup_discard_bytes"] += len(data)
                    microphone.discard(data)
            except BlockingIOError:
                pass
            count = pcm.api.snd_pcm_readi(capture, rx, FRAMES)
            if count != -11:
                count = pcm.checked(count)
                result["capture_frames"] += count
                rx_queue.append(C.string_at(rx, count * 2))
                C.memset(rx, 0, C.sizeof(rx))
            if rx_queue.data:
                try:
                    count = os.write(sink_fd, rx_queue.data)
                    rx_queue.consume(count)
                    result["pipewire_playback_bytes"] += count
                except BlockingIOError:
                    pass
            if pcm.checked(pcm.api.snd_pcm_avail_update(playback)) >= FRAMES:
                count = microphone.write(pcm, playback, tx)
                result["playback_frames"] += count
            time.sleep(0.001)
        if check:
            # A check finishing at the deadline still belongs to this run.
            result["links_checked"] += int(check.result())
        result["phase"] = "measured"
        result["prefill_frames"] = prefill
    except (
        OSError,
        RuntimeError,
        ValueError,
        KeyError,
        subprocess.SubprocessError,
    ) as error:
        result["phase"] = "stopped"
        # Never print subprocess output or exception text containing private fields.
        result["error_type"] = type(error).__name__
        if isinstance(error, RuntimeError):
            result["failure"] = str(error)
        if isinstance(error, KeyError) and error.args[0] in (
            "oneplus8_call_tx",
            "oneplus8_call_rx",
            "link.output.node",
            "link.input.node",
        ):
            result["error_key"] = error.args[0]
    finally:
        if started:
            result["seconds"] = round(time.monotonic() - started, 3)
        if gate:
            gate.cancel()
        # The PCM pair belongs to this process, never to independent PW policy.
        # Join pending gate work before restoring it; graph/control queries
        # run off the PCM loop but cannot outlive the paired route.
        monitor.shutdown(wait=True, cancel_futures=True)
        result.update(cleanup_route(pcm, children, gate))
        if control:
            control.close()
        if args.ready_fd is not None:
            os.close(args.ready_fd)
        tx_queue.clear()
        rx_queue.clear()
        C.memset(tx, 0, C.sizeof(tx))
        C.memset(rx, 0, C.sizeof(rx))
        result["buffers_discarded"] = True
        result["software_muted_frames"] = microphone.muted_frames
        result["pipewire_capture_muted_discard_bytes"] = microphone.discarded_bytes
        # Deliberate silence still paces the modem; underflow silence does not
        # qualify delivery from the headset. Muted capture is drained and counted.
        result["silence_frames"] = microphone.underrun_frames
    result["transfers_passed"] = transfers_passed(result, args.local_session)
    print(json.dumps(result), flush=True)
    return (
        0
        if result["transfers_passed"]
        and result["transmit_gate_restored"]
        and all(
            not item["drop"] and not item["close"] for item in result["close_results"]
        )
        else 1
    )


if __name__ == "__main__":
    raise SystemExit(main())
