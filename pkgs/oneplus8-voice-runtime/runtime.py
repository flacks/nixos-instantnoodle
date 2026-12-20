#!/usr/bin/env python3
"""Own the qualified call-audio helpers continuously on one validated boot."""

import argparse
import fcntl
import hashlib
import importlib.util
import json
import os
import re
import signal
import socket
import stat
import subprocess
import sys
import time
from pathlib import Path

import generation

TRANSPORT = Path("@transport@")
Q6VOICED = "@q6voiced@/bin/q6voiced"
RUN = Path("/run/oneplus8-voice-runtime")
CALIBRATION = Path("/sys/module/oneplus8_voice_calibration/parameters")
MAILBOX = Path("/sys/module/oneplus8_voice_mailbox/parameters")
HOST_PCM = "@host_pcm@" == "true"
IDLE_CONTROLS = {
    "VoiceMMode1 RX Topology": 0x1F825001 if HOST_PCM else 0x1000BFF2,
    "VoiceMMode1 TX Topology": 0x1F825002 if HOST_PCM else 0x10000003,
    "VoiceMMode1 Capture Mixer TX_CODEC_DMA_TX_3": "on",
    "TERT_MI2S_RX Voice Mixer VoiceMMode1": "on",
}
REQUIRED_MODULES = {
    "q6voice",
    "q6voice_dai",
    "q6cvs",
    "q6cvp",
    "qrtr",
    "snd_soc_sm8250",
    "oneplus8_voice_mailbox",
    "oneplus8_voice_oem_topology",
    "oneplus8_voice_oem_tx_topology",
}


def command(argv, *, timeout=10):
    return subprocess.run(
        argv, text=True, capture_output=True, check=True, timeout=timeout
    ).stdout.strip()


def wait_idle_modem(timeout=30):
    # systemd readiness precedes ModemManager's asynchronous modem discovery.
    # Reused boot preparation does not wait again after a daemon restart.
    deadline = time.monotonic() + timeout
    notify("STATUS=Waiting for the modem call interface")
    while (remaining := deadline - time.monotonic()) > 0:
        try:
            calls = command(
                [
                    "busctl",
                    "call",
                    "org.freedesktop.ModemManager1",
                    "/org/freedesktop/ModemManager1/Modem/0",
                    "org.freedesktop.DBus.Properties",
                    "Get",
                    "ss",
                    "org.freedesktop.ModemManager1.Modem.Voice",
                    "Calls",
                ],
                timeout=min(2, remaining),
            )
        except (subprocess.CalledProcessError, subprocess.TimeoutExpired):
            pass
        else:
            if calls != "v ao 0":
                raise RuntimeError(
                    "Finish the current call before starting voice support"
                )
            return
        remaining = deadline - time.monotonic()
        if remaining > 0:
            time.sleep(min(0.5, remaining))
    raise RuntimeError("Modem call interface did not become ready")


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def audio_identity(command=command):
    properties = dict(
        line.split("=", 1)
        for line in command(
            [
                "systemctl",
                "show",
                "oneplus8-audio-pd.service",
                "--property=MainPID",
                "--property=InvocationID",
            ]
        ).splitlines()
    )
    pid = properties.get("MainPID", "")
    invocation = properties.get("InvocationID", "")
    if (
        not pid.isdecimal()
        or int(pid) == 0
        or not re.fullmatch(r"[0-9a-f]{32}", invocation)
    ):
        raise RuntimeError("AudioPD is unavailable")
    return {"pid": pid, "invocation": invocation}


def require_audio_owner(config, command=command):
    identity = audio_identity(command)
    if identity != config.get("audio_pd"):
        raise RuntimeError("AudioPD restarted; voice must be requalified")
    return identity


def require_voice_owner(config, root=Path("/")):
    generation.require_owner(config, root)
    try:
        return require_audio_owner(config, command)
    except subprocess.TimeoutExpired:
        # Only retry the read-only systemctl show, never preparation or
        # calibration. Bind the new observation to the same publication.
        generation.require_owner(config, root)
        identity = require_audio_owner(config, lambda argv: command(argv, timeout=2))
        generation.require_owner(config, root)
        return identity


def read_configuration(path):
    with path.open() as source:
        mode = os.fstat(source.fileno())
        if mode.st_uid or not stat.S_ISREG(mode.st_mode) or mode.st_mode & 0o022:
            raise RuntimeError(
                "Voice qualification file must be root-owned and non-writable"
            )
        config = json.load(source)
    if set(config["modules"]) != REQUIRED_MODULES:
        raise RuntimeError("Incomplete voice kernel qualification")
    if not re.fullmatch(
        r"/nix/store/[a-z0-9]{32}-[^/]+/lib/modules/[^/]+/extra/oneplus8_voice_calibration\.ko",
        config["provider"],
    ):
        raise RuntimeError("Invalid calibration provider path")
    if not all(
        re.fullmatch(r"[0-9a-f]{64}", value)
        for value in [
            *config["modules"].values(),
            config["provider_sha256"],
            config["provider_note_sha256"],
        ]
    ):
        raise RuntimeError("Invalid module identity")
    generation.enabled(config)
    if "modem" in config:
        generation.validate_identity(config["modem"])
    return config


def validate_boot(config):
    if Path("/proc/sys/kernel/random/boot_id").read_text().strip() != config["boot"]:
        raise RuntimeError("Voice setup must be requalified after reboot")
    if (
        b"oneplus,instantnoodle\0"
        not in Path("/proc/device-tree/compatible").read_bytes()
    ):
        raise RuntimeError("Unexpected phone model")
    if str(Path("/run/booted-system/kernel").resolve().parent) != config["kernel"]:
        raise RuntimeError("Voice kernel changed")
    for name, expected in config["modules"].items():
        if digest(Path("/sys/module") / name / "notes/.note.gnu.build-id") != expected:
            raise RuntimeError("Qualified voice module changed: " + name)
    if digest(config["provider"]) != config["provider_sha256"]:
        raise RuntimeError("Calibration provider changed")
    generation.require_owner(config)


def balanced(params=CALIBRATION):
    return (
        (params / "retained").read_text().strip() == "N"
        and (params / "invalidated").read_text().strip() == "N"
        and (params / "prepared").read_text().strip()
        == (params / "released").read_text().strip()
    )


def mixer(card, name, value=None):
    argv = [
        "amixer",
        "-c",
        str(card),
        "cget" if value is None else "cset",
        "name=" + name,
    ]
    if value is not None:
        argv.append(str(value))
    values = re.findall(r"^\s*: values=(.*)$", command(argv), re.MULTILINE)
    if len(values) != 1:
        raise RuntimeError("Cannot read voice mixer control")
    return values[0]


def notify(message):
    address = os.environ.get("NOTIFY_SOCKET")
    if not address:
        return
    if address.startswith("@"):
        address = "\0" + address[1:]
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as conn:
        conn.sendto(message.encode(), address)


def save(state):
    temporary = RUN / "state.new"
    temporary.write_text(json.dumps(state, indent=2) + "\n")
    temporary.chmod(0o600)
    temporary.replace(RUN / "state.json")


def stop_children(children):
    # q6voiced is last: close sessions before withdrawing either transport.
    for child in reversed(children):
        if child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=15)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait(timeout=5)


def finish_runtime(state, children, loaded, baseline, card):
    # A retirement receipt exists only after joins and acknowledged DSP release.
    stop_children(children)
    state["children_joined"] = True
    if loaded:
        state["calibration_balanced"] = balanced()
        if state["calibration_balanced"]:
            command(["rmmod", "oneplus8_voice_calibration"])
        else:
            state["phase"] = "failed"
    # Restore selectors only after PCM close and acknowledged DSP release.
    if not CALIBRATION.exists():
        for name, value in reversed(baseline.items()):
            mixer(card, name, value)
    state["finished"] = time.time()
    save(state)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qualification", type=Path, required=True)
    args = parser.parse_args()
    if os.geteuid():
        raise RuntimeError("Voice runtime requires root")
    os.umask(0o077)
    RUN.mkdir(mode=0o700, exist_ok=True)
    lock = (RUN / "lock").open("w")
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    save({"phase": "validating", "started": time.time()})
    config = read_configuration(args.qualification)
    validate_boot(config)
    if HOST_PCM:
        topology = Path("/sys/module/oneplus8_voice_pcm_topology/parameters")
        if any(
            (topology / name).read_text().strip() != "Y"
            for name in ("arm", "registered")
        ):
            raise RuntimeError(
                "Prepare the qualified PCM tap definitions before voice startup"
            )
    library = TRANSPORT / "share/oneplus8-voice-transport-diagnostic"
    sys.path.insert(0, str(library))
    import lifetime

    spec = importlib.util.spec_from_file_location(
        "probe", library / "oneplus8-voice-pdr-probe.py"
    )
    probe = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(probe)
    lifetime.check_mailbox()
    if CALIBRATION.exists():
        raise RuntimeError("Calibration already owned; refusing a second runtime")
    # Refuse to change routes or topologies underneath an established call.
    wait_idle_modem()
    pcms = re.findall(
        r"^(\d+)-(\d+): VoiceMMode1 .*playback 1 : capture 1$",
        Path("/proc/asound/pcm").read_text(),
        re.MULTILINE,
    )
    if len(pcms) != 1:
        raise RuntimeError("Expected one duplex voice PCM")
    card, device = map(int, pcms[0])
    audio = require_voice_owner(config)
    conn = probe.QRTR()
    try:
        reply = conn.query((5, 3), 0x20, probe.tlv(1, b"\1") + probe.tlv(2, probe.PATH))
        conn.query((5, 3), 0x20, probe.tlv(1, b"\0") + probe.tlv(2, probe.PATH))
        if reply.get(16) != bytes.fromhex("ffffff1f"):
            raise RuntimeError("Real AudioPD state is not UP")
    finally:
        conn.close()
    # The UP query does not prove that the prepared process is still alive.
    require_voice_owner(config)
    children, baseline = [], {}
    loaded = False
    stopping = False
    state = {"boot": config["boot"], "phase": "starting", "started": time.time()}
    if generation.enabled(config):
        state["modem"] = config["modem"]

    def stop(signum, frame):
        nonlocal stopping
        stopping = True

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    try:
        # q6voiced owns PCM lifetime. Calls may request HiFi before q6voiced
        # sees hangup, so UCM must not tear down these busy DSP selectors.
        # Configuring them while idle does not start a PCM or power its route.
        for name, value in IDLE_CONTROLS.items():
            baseline[name] = mixer(card, name)
            if mixer(card, name, value) != str(value):
                raise RuntimeError("Voice mixer control did not apply")
        command(
            [
                "insmod",
                config["provider"],
                "arm=1",
                "device_config=1",
                "processor_calibration=2",
                "rx_mfc=1",
            ]
        )
        loaded = True
        if (
            digest(CALIBRATION.parent / "notes/.note.gnu.build-id")
            != config["provider_note_sha256"]
        ):
            raise RuntimeError("Loaded calibration identity differs")
        for kind in ("pdr-direct", "apr"):
            prefix = Path("/run/oneplus8-voice-" + kind + "-relay-runtime")
            prefix.with_suffix(".json").unlink(missing_ok=True)
            prefix.with_suffix(".ready").unlink(missing_ok=True)
            children.append(
                subprocess.Popen(
                    [
                        str(TRANSPORT / "bin" / ("oneplus8-voice-" + kind + "-relay")),
                        "--label",
                        "runtime",
                        "--serve",
                        "--qualification",
                        str(args.qualification),
                    ],
                    env={**os.environ, "ONEPLUS8_EXPECTED_BOOT": config["boot"]},
                )
            )
        deadline = time.monotonic() + 30
        while True:
            if stopping or any(child.poll() is not None for child in children):
                raise RuntimeError("Voice transport stopped during preparation")
            apr = Path("/run/oneplus8-voice-apr-relay-runtime.json")
            if apr.exists():
                try:
                    events = json.loads(apr.read_text()).get("events", [])
                except json.JSONDecodeError:
                    events = []
                if any(event.get("kind") == "transport handshake" for event in events):
                    break
            if time.monotonic() >= deadline:
                raise RuntimeError("Modem audio handshake did not arrive")
            time.sleep(0.1)
        require_voice_owner(config)
        children.append(
            subprocess.Popen(
                [
                    Q6VOICED,
                    f"hw:{card},{device}",
                    "--wake-lease",
                    str(MAILBOX / "renew_seconds"),
                ]
            )
        )
        state.update(phase="ready", ready=time.time(), audio_pd=audio)
        save(state)
        notify("READY=1\nSTATUS=Call audio available; no test deadline")
        while not stopping:
            if any(child.poll() is not None for child in children):
                raise RuntimeError("Voice helper exited; audio unavailable")
            lifetime.check_mailbox()
            require_voice_owner(config)
            time.sleep(1)
        state["phase"] = "stopped"
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        # Do not serialize subprocess output or unrestricted exception messages.
        state.update(phase="failed", error_type=type(error).__name__)
        if isinstance(error, RuntimeError):
            state["reason"] = str(error)
        print(
            "Call audio unavailable: voice runtime stopped", file=sys.stderr, flush=True
        )
        notify("STATUS=Call audio unavailable; inspect the voice runtime service")
    finally:
        finish_runtime(state, children, loaded, baseline, card)
    return 0 if state["phase"] == "stopped" else 1


if __name__ == "__main__":
    raise SystemExit(main())
