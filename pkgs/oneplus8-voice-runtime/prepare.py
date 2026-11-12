"""Prepare the qualified voice helpers once, on their matching kernel boot."""

import argparse
import importlib.util
import json
import os
import re
import subprocess
import time
from pathlib import Path

import runtime
import generation

HELPERS = (
    "oneplus8_voice_oem_topology",
    "oneplus8_voice_oem_tx_topology",
    "oneplus8_voice_mailbox",
)


def module_matches(root, name, expected):
    note = root / "sys/module" / name / "notes/.note.gnu.build-id"
    return note.exists() and runtime.digest(note) == expected


def _create_json(path, value):
    with path.open("x") as target:
        os.fchmod(target.fileno(), 0o600)
        json.dump(value, target, indent=2)
        target.flush()
        os.fsync(target.fileno())


def _replace_json(path, value):
    temporary = path.with_suffix(".new")
    _create_json(temporary, value)
    temporary.replace(path)


def _generation_journal(qualified, phase):
    return {key: qualified[key] for key in ("boot", "kernel", "audio_pd", "modem")} | {
        "version": 2, "phase": phase,
    }


def _complete_generation(qualified, qualification, journal, root, command):
    _replace_json(qualification, qualified)
    runtime.require_audio_owner(qualified, command)
    generation.require_owner(qualified, root)
    _replace_json(journal, _generation_journal(qualified, "ready"))


def _prepare_generation(qualified, qualification, root, command):
    target = generation.current_status(root).context_generation
    journal = root / "run/oneplus8-voice-boot.json"
    if journal.exists():
        state = json.loads(journal.read_text())
        if (type(state) is not dict or type(state.get("version")) is not int
                or state.get("version") != 2 or state.get("phase") != "ready"):
            raise RuntimeError("Voice preparation already attempted; inspect before retrying")
        generation.validate_identity(state.get("modem"))
        previous = runtime.read_configuration(qualification)
        old = generation.validate_identity(previous.get("modem"))
        if (previous != dict(qualified, modem=old)
                or state != _generation_journal(previous, "ready")):
            raise RuntimeError("Voice qualification changed")
        if not all(module_matches(root, name, digest)
                   for name, digest in qualified["modules"].items()):
            raise RuntimeError("Qualified voice helper changed")
        current = generation.observe(root)
        qualified = dict(qualified, modem=current)
        if current == old:
            generation.require_owner(qualified, root)
            return
        if current["generation"] <= old["generation"] or current["mailbox_sequence"] <= old["mailbox_sequence"]:
            raise RuntimeError("Voice modem generation or publication did not advance")
        # The runtime owns this same lock until its children have joined and
        # acknowledged calibration release has completed. Never stop or unload
        # anything here, and never erase an earlier uncertain journal.
        with generation.retired_runtime(previous, root):
            runtime.require_audio_owner(qualified, command)
            generation.require_owner(qualified, root)
            _replace_json(journal, _generation_journal(qualified, "preparing"))
            _complete_generation(qualified, qualification, journal, root, command)
        return
    if qualification.exists() or any((root / "sys/module" / n).exists() for n in HELPERS):
        raise RuntimeError("Voice helpers already have another owner")
    _create_json(journal, dict(version=2, boot=qualified["boot"],
                             kernel=qualified["kernel"], audio_pd=qualified["audio_pd"],
                             generation=target, phase="preparing"))
    for name in HELPERS:
        runtime.require_audio_owner(qualified, command)
        if generation.current_status(root).context_generation != target:
            raise RuntimeError("Modem generation changed during voice preparation")
        args = ["insmod", qualified["module_files"][name], "arm=1"]
        if name == "oneplus8_voice_mailbox":
            args += ["hold_seconds=1", "recover=1"]
        command(args)
        if not module_matches(root, name, qualified["modules"][name]):
            raise RuntimeError("Loaded helper differs from the boot manifest")
    current = generation.observe(root)
    if current["generation"] != target:
        raise RuntimeError("Modem generation changed during voice preparation")
    qualified = dict(qualified, modem=current)
    runtime.require_audio_owner(qualified, command)
    generation.require_owner(qualified, root)
    _complete_generation(qualified, qualification, journal, root, command)


def prepare(config, qualification, root=Path("/"), command=runtime.command):
    boot = (root / "proc/sys/kernel/random/boot_id").read_text().strip()
    kernel = str((root / "run/booted-system/kernel").resolve().parent)
    if config["kernel"] != kernel:
        raise RuntimeError("Boot the matching voice kernel before preparation")
    if (
        b"oneplus,instantnoodle\0"
        not in (root / "proc/device-tree/compatible").read_bytes()
    ):
        raise RuntimeError("Unexpected phone model")
    if not all(
        module_matches(root, name, digest)
        for name, digest in config["modules"].items()
        if name not in HELPERS
    ):
        raise RuntimeError("Voice kernel modules are missing or have changed")
    audio = runtime.audio_identity(command)
    qualified = {**config, "boot": boot, "audio_pd": audio}
    if generation.enabled(config):
        return _prepare_generation(qualified, qualification, root, command)
    journal = root / "run/oneplus8-voice-boot.json"
    params = root / "sys/module/oneplus8_voice_mailbox/parameters"
    if journal.exists():
        state = json.loads(journal.read_text())
        if state != {"boot": boot, "audio_pd": audio, "phase": "ready"}:
            raise RuntimeError(
                "Voice preparation already attempted; inspect before retrying"
            )
        existing = runtime.read_configuration(qualification)
        if existing != qualified:
            raise RuntimeError("Voice qualification changed")
        if (
            not all(
                module_matches(root, name, digest)
                for name, digest in config["modules"].items()
            )
            or (params / "result").read_text().strip() != "0"
            or (params / "invalidated").read_text().strip() != "N"
        ):
            raise RuntimeError("Voice state changed; reboot recovery is required")
        return
    if qualification.exists() or any(
        (root / "sys/module" / n).exists() for n in HELPERS
    ):
        raise RuntimeError("Voice helpers already have another owner")
    # Record ownership BEFORE any firmware registration. A failure after an
    # accepted request must never lead to blind duplicate publication or unload.
    with journal.open("x") as target:
        os.fchmod(target.fileno(), 0o600)
        json.dump({"boot": boot, "audio_pd": audio, "phase": "preparing"}, target)
    for name in HELPERS:
        runtime.require_audio_owner(qualified, command)
        args = ["insmod", config["module_files"][name], "arm=1"]
        if name == "oneplus8_voice_mailbox":
            args.append("hold_seconds=1")
        command(args)
        if not module_matches(root, name, config["modules"][name]):
            raise RuntimeError("Loaded helper differs from the boot manifest")
    if (params / "result").read_text().strip() != "0" or (
        params / "invalidated"
    ).read_text().strip() != "N":
        raise RuntimeError("Voice mailbox was not acknowledged")
    runtime.require_audio_owner(qualified, command)
    temporary = qualification.with_suffix(".new")
    with temporary.open("x") as target:
        os.fchmod(target.fileno(), 0o600)
        json.dump(qualified, target, indent=2)
    temporary.replace(qualification)
    journal.write_text(json.dumps({"boot": boot, "audio_pd": audio, "phase": "ready"}))


def kernel_ready(config, root=Path("/")):
    if not any((root / "sys/bus/mhi/devices").glob("*_AUDIO_VOICE_0")):
        return False
    if not all(
        module_matches(root, name, digest)
        for name, digest in config["modules"].items()
        if name not in HELPERS
    ):
        return False
    try:
        pcms = (root / "proc/asound/pcm").read_text()
    except FileNotFoundError:
        return False
    return (
        len(
            re.findall(
                r"^\d+-\d+: VoiceMMode1 .*playback 1 : capture 1$", pcms, re.MULTILINE
            )
        )
        == 1
    )


def wait_ready(config):
    library = runtime.TRANSPORT / "share/oneplus8-voice-transport-diagnostic"
    spec = importlib.util.spec_from_file_location(
        "probe", library / "oneplus8-voice-pdr-probe.py"
    )
    probe = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(probe)
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        # systemd's ModemManager readiness precedes actual modem discovery.
        # Do not publish the one-boot mailbox before its MHI child exists.
        if not kernel_ready(config):
            time.sleep(1)
            continue
        try:
            calls = runtime.command(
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
                ]
            )
            if calls != "v ao 0":
                time.sleep(1)
                continue
        except (OSError, subprocess.SubprocessError):
            time.sleep(1)
            continue
        conn = probe.QRTR()
        try:
            reply = conn.query(
                (5, 3), 0x20, probe.tlv(1, b"\1") + probe.tlv(2, probe.PATH)
            )
            conn.query((5, 3), 0x20, probe.tlv(1, b"\0") + probe.tlv(2, probe.PATH))
            if reply.get(16) == bytes.fromhex("ffffff1f"):
                return
        except (OSError, RuntimeError, TimeoutError):
            pass
        finally:
            conn.close()
        time.sleep(1)
    raise RuntimeError("Voice kernel or real AudioPD readiness timed out")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--qualification", type=Path, required=True)
    args = parser.parse_args()
    if os.geteuid():
        raise RuntimeError("Voice preparation requires root")
    os.umask(0o077)
    config = runtime.read_configuration(args.manifest)
    if str(Path("/run/booted-system/kernel").resolve().parent) != config["kernel"]:
        raise RuntimeError("Boot the matching voice kernel before preparation")
    wait_ready(config)
    prepare(config, args.qualification)


if __name__ == "__main__":
    main()
