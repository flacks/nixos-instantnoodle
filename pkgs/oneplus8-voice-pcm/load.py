"""Load the leaf ALSA endpoint only on its qualified, matching kernel boot."""

import argparse
import hashlib
import json
import os
import stat
import subprocess
from pathlib import Path


def read_configuration(path):
    with path.open() as source:
        mode = os.fstat(source.fileno())
        if mode.st_uid or not stat.S_ISREG(mode.st_mode) or mode.st_mode & 0o022:
            raise RuntimeError("PCM configuration must be root-owned and non-writable")
        return json.load(source)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def command(argv):
    return subprocess.check_output(argv, text=True, timeout=15).strip()


def load(manifest, qualification, root=Path("/"), run=command):
    boot = (root / "proc/sys/kernel/random/boot_id").read_text().strip()
    kernel = str((root / "run/booted-system/kernel").resolve().parent)
    if qualification["boot"] != boot or not (
        manifest["kernel"] == qualification["kernel"] == kernel
    ):
        raise RuntimeError("Boot and prepare the matching host-PCM kernel first")
    if (
        b"oneplus,instantnoodle\0"
        not in (root / "proc/device-tree/compatible").read_bytes()
    ):
        raise RuntimeError("Unexpected phone model")
    notes = {**qualification["modules"], **manifest["core"]}
    for name, expected in notes.items():
        if digest(root / "sys/module" / name / "notes/.note.gnu.build-id") != expected:
            raise RuntimeError("Loaded voice module differs from the PCM manifest")
    if (
        run(
            [
                "busctl",
                "get-property",
                "org.freedesktop.ModemManager1",
                "/org/freedesktop/ModemManager1/Modem/0",
                "org.freedesktop.ModemManager1.Modem.Voice",
                "Calls",
            ]
        )
        != "ao 0"
    ):
        raise RuntimeError("Finish the current call before loading host PCM")
    for definition in (manifest, manifest["topology"]):
        if digest(Path(definition["module"])) != definition["sha256"]:
            raise RuntimeError("PCM module file changed")
    module = root / "sys/module/oneplus8_voice_pcm"
    if not module.exists():
        run(["insmod", manifest["module"], "arm=1"])
    if digest(module / "notes/.note.gnu.build-id") != manifest["note_sha256"]:
        raise RuntimeError(
            "Loaded PCM endpoint differs; reboot instead of replacing it"
        )
    if (module / "parameters/arm").read_text().strip() != "Y":
        raise RuntimeError("PCM endpoint is not armed")
    topology = root / "sys/module/oneplus8_voice_pcm_topology"
    definition = manifest["topology"]
    if not topology.exists():
        run(["insmod", definition["module"], "arm=1"])
    if digest(topology / "notes/.note.gnu.build-id") != definition["note_sha256"]:
        raise RuntimeError(
            "Loaded PCM topology differs; reboot instead of replacing it"
        )
    if any(
        (topology / "parameters" / name).read_text().strip() != "Y"
        for name in ("arm", "registered")
    ):
        raise RuntimeError("PCM tap definitions are not armed and registered")
    cards = list((root / "proc/asound").glob("card*/id"))
    if sum(path.read_text().strip() == "Q6Voice" for path in cards) != 1:
        raise RuntimeError("Expected one modem PCM card")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("--qualification", required=True, type=Path)
    args = parser.parse_args()
    if os.geteuid():
        raise RuntimeError("PCM preparation requires root")
    load(read_configuration(args.manifest), read_configuration(args.qualification))
    print("Modem PCM endpoint loaded; no call streams opened", flush=True)


if __name__ == "__main__":
    main()
