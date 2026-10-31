"""Bind a voice boot configuration to the built kernel and helper modules."""

import argparse
import hashlib
import json
from pathlib import Path

from elftools.elf.elffile import ELFFile


def identity(path):
    with path.open("rb") as source:
        elf = ELFFile(source)
        if elf.header["e_machine"] != "EM_AARCH64":
            raise ValueError("Voice module is not AArch64")
        note = elf.get_section_by_name(".note.gnu.build-id")
        if note is None:
            raise ValueError("Voice module has no build identity")
        return hashlib.sha256(note.data()).hexdigest()


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("kernel", type=Path)
parser.add_argument("modules", type=Path)
parser.add_argument("release")
parser.add_argument("--operational-modem", action="store_true")
args = parser.parse_args()
base = args.kernel / "lib/modules" / args.release / "kernel"
extra = args.modules / "lib/modules" / args.release / "extra"
paths = {
    "q6voice": base / "sound/soc/qcom/qdsp6/q6voice.ko",
    "q6voice_dai": base / "sound/soc/qcom/qdsp6/q6voice-dai.ko",
    "q6cvs": base / "sound/soc/qcom/qdsp6/q6cvs.ko",
    "q6cvp": base / "sound/soc/qcom/qdsp6/q6cvp.ko",
    "qrtr": base / "net/qrtr/qrtr.ko",
    "snd_soc_sm8250": base / "sound/soc/qcom/snd-soc-sm8250.ko",
}
for name in ("mailbox", "oem_topology", "oem_tx_topology"):
    name = "oneplus8_voice_" + name
    paths[name] = extra / (name + ".ko")
provider = extra / "oneplus8_voice_calibration.ko"
print(
    json.dumps(
        {
            **({"operational_modem": True} if args.operational_modem else {}),
            "boot": "",
            "kernel": str(args.kernel),
            "provider": str(provider),
            "provider_sha256": hashlib.sha256(provider.read_bytes()).hexdigest(),
            "provider_note_sha256": identity(provider),
            "modules": {name: identity(path) for name, path in paths.items()},
            "module_files": {name: str(path) for name, path in paths.items()},
        },
        indent=2,
    )
)
