"""Execute verified PCM actions; the caller owns route and mute intent."""

import json
import os
import re
import select
import socket
import stat
import subprocess
import sys
from pathlib import Path

INHIBIT = "VoiceMMode1 Capture Inhibit Switch"

CONTROLS = (
    "SpkrLeft Amplifier Playback Switch",
    "SpkrRight Amplifier Playback Switch",
    "TX DMIC MUX0",
)


def read_root_json(path):
    with Path(path).open() as source:
        mode = os.fstat(source.fileno())
        if mode.st_uid or not stat.S_ISREG(mode.st_mode) or mode.st_mode & 0o022:
            raise RuntimeError("Untrusted voice identity file")
        return json.load(source)


def runtime_unit(config):
    mode = config.get("operational_modem", False)
    if mode is False:
        return "oneplus8-voice-runtime"
    if mode is not True:
        raise RuntimeError("Invalid operational voice mode")
    identity = config.get("modem")
    generation = identity.get("generation") if type(identity) is dict else None
    unit = os.environ.get("ONEPLUS8_VOICE_RUNTIME_UNIT", "")
    match = re.fullmatch(
        r"oneplus8-voice-runtime@g([1-9][0-9]*)-[0-9a-f]{32}\.service", unit
    )
    if (
        type(generation) is not int
        or generation <= 0
        or not match
        or match[1] != str(generation)
    ):
        raise RuntimeError(
            "Voice runtime instance does not match the qualified modem generation"
        )
    return unit


class Hardware:
    def __init__(self, runtime, bridge, args):
        self.runtime, self.bridge, self.args = runtime, bridge, args
        self.config = runtime.read_configuration(Path(args.qualification))
        self.manifest = read_root_json(args.manifest)
        self.child = self.control = None
        self.call = self.bound = None
        self.control_serial = 0
        self.record = {
            "boot": self.config["boot"],
            "dirty": False,
            "controls": {},
            "clean": True,
        }
        if self.config.get("operational_modem") is True:
            self.record["modem"] = dict(self.config["modem"])
        self.validate()

    def require_retired(self, previous):
        self.runtime.generation.require_retired_route(previous, self.config)
        if not self.pcm_closed():
            raise RuntimeError("Previous route PCM is not closed")
        self.validate()

    def save(self):
        path = Path(self.args.state)
        temporary = path.with_suffix(".new")
        temporary.write_text(json.dumps(self.record) + "\n")
        temporary.chmod(0o600)
        temporary.replace(path)

    def validate(self):
        runtime, manifest = self.runtime, self.manifest
        unit_name = runtime_unit(self.config)
        runtime.validate_boot(self.config)
        if self.mixer(INHIBIT) not in ("on", "off"):
            raise RuntimeError("Independent transmit inhibition is unavailable")
        audio = runtime.require_audio_owner(self.config)
        if manifest["kernel"] != self.config["kernel"]:
            raise RuntimeError("PCM and voice kernels differ")
        notes = dict(manifest["core"])
        notes["oneplus8_voice_pcm"] = manifest["note_sha256"]
        notes["oneplus8_voice_pcm_topology"] = manifest["topology"]["note_sha256"]
        for name, expected in notes.items():
            if (
                runtime.digest(Path("/sys/module") / name / "notes/.note.gnu.build-id")
                != expected
            ):
                raise RuntimeError("PCM identity changed")
        for name, params in (
            ("oneplus8_voice_pcm", ("arm",)),
            ("oneplus8_voice_pcm_topology", ("arm", "registered")),
        ):
            if any(
                (Path("/sys/module") / name / "parameters" / key).read_text().strip()
                != "Y"
                for key in params
            ):
                raise RuntimeError("PCM transport is not prepared")
        state = read_root_json("/run/oneplus8-voice-runtime/state.json")
        if (
            state.get("phase") != "ready"
            or state.get("boot") != self.config["boot"]
            or state.get("audio_pd") != audio
            or (
                self.config.get("operational_modem") is True
                and state.get("modem") != self.config["modem"]
            )
        ):
            raise RuntimeError("Voice runtime is not ready")
        unit = self.bridge.command(
            [
                "systemctl",
                "show",
                unit_name,
                "-p",
                "MainPID",
                "-p",
                "InvocationID",
                "-p",
                "ActiveState",
            ]
        )
        unit = dict(line.split("=", 1) for line in unit.splitlines())
        if (
            unit.get("ActiveState") != "active"
            or not unit.get("MainPID", "").isdecimal()
            or int(unit["MainPID"]) == 0
            or not re.fullmatch(r"[0-9a-f]{32}", unit.get("InvocationID", ""))
        ):
            raise RuntimeError("Voice owner disappeared")
        owner = self.bridge.command(
            [
                "busctl",
                "call",
                "org.freedesktop.DBus",
                "/org/freedesktop/DBus",
                "org.freedesktop.DBus",
                "GetNameOwner",
                "s",
                "org.freedesktop.ModemManager1",
            ]
        )
        owner = owner.strip()
        if not re.fullmatch(r's ":[0-9]+\.[0-9]+"', owner):
            raise RuntimeError("Modem owner is unavailable")
        return {"runtime": unit, "audio_pd": audio, "modem": owner}

    def bind(self, call):
        if (
            self.bound
            or not self.pcm_closed()
            or not self.bridge.active(call)
            or self.mixer(INHIBIT) != "off"
        ):
            raise RuntimeError("Call or paired PCM unavailable")
        self.bound = self.validate()
        self.call = call
        self.check()

    def check(self):
        if self.validate() != self.bound or not self.bridge.active(self.call):
            raise RuntimeError("Bound call or voice runtime ended")
        if self.child and self.child.poll() is not None:
            raise RuntimeError("Paired stream stopped")

    @staticmethod
    def pcm_closed():
        return all(
            Path(f"/proc/asound/Q6Voice/pcm0{direction}/sub0/status")
            .read_text()
            .strip()
            == "closed"
            for direction in "pc"
        )

    def dirty(self):
        self.record.update(dirty=True, clean=False)
        self.save()

    def mixer(self, name, value=None):
        return self.runtime.mixer("OnePlus8", name, value)

    def gate(self, enabled):
        if self.bridge.transmit_switch(enabled) is not enabled:
            raise RuntimeError("Transmit gate did not apply")

    def inhibit(self, inhibited):
        value = "on" if inhibited else "off"
        # A successful write/ACK is required; cached readback alone cannot
        # establish DSP silence after a lost command response.
        if self.mixer(INHIBIT, value) != value:
            raise RuntimeError("Transmit inhibition did not apply")

    def control_mute(self, muted):
        if not self.child or self.child.poll() is not None or not self.control:
            raise RuntimeError("No live headset owner")
        self.control_serial += 1
        message = {"serial": self.control_serial, "muted": muted}
        self.control.send(json.dumps(message).encode())
        data, _, flags, _ = self.control.recvmsg(256)
        if flags & socket.MSG_TRUNC or json.loads(data) != message:
            raise RuntimeError("Microphone state was not acknowledged")

    def stop(self):
        if self.child is None:
            try:
                if not self.pcm_closed():
                    raise RuntimeError("Another owner holds modem PCM")
            finally:
                if self.control:
                    self.control.close()
                    self.control = None
            return
        if self.child.poll() is None:
            self.child.terminate()
        try:
            output, _ = self.child.communicate(timeout=20)
        except subprocess.TimeoutExpired:
            self.child.kill()
            self.child.wait(timeout=5)
            raise RuntimeError(
                "Paired stop timed out; ownership is uncertain"
            ) from None
        finally:
            if self.control:
                self.control.close()
                self.control = None
        try:
            result = json.loads(output)
        except (TypeError, ValueError):
            raise RuntimeError(
                "Paired stop returned no valid cleanup receipt"
            ) from None
        if not isinstance(result, dict):
            raise RuntimeError("Paired stop returned no valid cleanup receipt")
        if not (
            result.get("buffers_discarded")
            and result.get("transmit_gate_restored")
            and len(result.get("close_results", [])) == 2
            and all(item == {"drop": 0, "close": 0} for item in result["close_results"])
            and self.pcm_closed()
        ):
            raise RuntimeError("Paired stop was not confirmed")
        self.child = None

    def quiesce(self):
        self.dirty()
        try:
            self.inhibit(True)
            if self.child:
                self.control_mute(True)
        finally:
            # Also close the clock gate if the application acknowledgement was
            # lost. Never restore the phone microphone before pair-close proof.
            try:
                self.gate(False)
            finally:
                self.stop()

    def prepare(self, source, sink):
        if self.child or not self.pcm_closed():
            raise RuntimeError("Drain preceding PCM first")
        self.bridge.require_targets(source, sink, False)
        self.dirty()
        self.inhibit(True)
        for name in CONTROLS:
            applied = "0" if name == "TX DMIC MUX0" else "off"
            if name not in self.record["controls"]:
                self.record["controls"][name] = {
                    "before": self.mixer(name),
                    "applied": applied,
                }
            self.save()
            if self.mixer(name, applied) != applied:
                raise RuntimeError("Native route isolation failed")
        # The native microphone is now isolated. The paired bridge opens the
        # TX clock only after its silent software-mute path is ready. Leaving
        # the independent hold asserted would prevent PCM readiness entirely.
        self.gate(False)
        self.inhibit(False)
        parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        read_fd, write_fd = os.pipe()
        self.control = parent
        self.control.settimeout(2)
        self.control_serial = 0
        try:
            try:
                self.child = subprocess.Popen(
                    [
                        sys.executable,
                        "-I",
                        self.args.bridge_script,
                        "--kernel",
                        self.config["kernel"],
                        "--library",
                        self.args.library,
                        "--source",
                        source,
                        "--sink",
                        sink,
                        "--active-call",
                        self.call,
                        "--unmute-transmit",
                        "--serve",
                        "--ready-fd",
                        str(write_fd),
                        "--control-fd",
                        str(child.fileno()),
                    ],
                    pass_fds=(write_fd, child.fileno()),
                    stdin=subprocess.DEVNULL,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL,
                    text=True,
                )
            finally:
                child.close()
                os.close(write_fd)
            if (
                not select.select([read_fd], [], [], 10)[0]
                or os.read(read_fd, 1) != b"1"
            ):
                raise RuntimeError("Headset preparation did not become ready")
            self.check()
            self.control_mute(True)
        finally:
            os.close(read_fd)

    def mute(self, muted, headset):
        self.dirty()
        if headset:
            self.control_mute(muted)
        else:
            if self.child or not self.pcm_closed():
                raise RuntimeError("Native mute requires a drained headset")
            self.gate(not muted)
            self.inhibit(False)

    def restore(self):
        if self.child or not self.pcm_closed():
            raise RuntimeError("Cannot restore native controls over paired PCM")
        self.inhibit(True)
        self.gate(False)
        for name, value in reversed(list(self.record["controls"].items())):
            # Preserve a newer mixer choice; do not blindly replay a stale one.
            if (
                self.mixer(name) == value["applied"]
                and self.mixer(name, value["before"]) != value["before"]
            ):
                raise RuntimeError("Native control restoration failed")
            del self.record["controls"][name]
            self.save()

    def cleanup(self):
        if not self.record["dirty"]:
            return
        # A replaced runtime is not authority to reuse its PCM. Cleanup still
        # closes our child, but hardware restoration requires the same boot.
        try:
            self.runtime.validate_boot(self.config)
            self.inhibit(True)
            self.gate(False)
        finally:
            self.stop()
        self.restore()
        self.inhibit(False)
        self.record.update(clean=True, dirty=False)
        self.save()
