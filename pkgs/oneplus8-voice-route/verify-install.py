"""Exercise the installed route consumer, substituting only hardware access."""

import importlib
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch


output, runtime, bridge = (Path(p).resolve(strict=True) for p in sys.argv[1:])
library = output / "share/oneplus8-voice-route"
runtime_library = runtime / "share/oneplus8-voice-runtime"
bridge_library = bridge / "share/oneplus8-voice-pipewire"
sys.path.insert(0, str(library))
import main


seen = []


def qualification(runtime_module, bridge_module, args):
    assert Path(runtime_module.__file__).resolve() == runtime_library / "runtime.py"
    assert Path(bridge_module.__file__).resolve() == bridge_library / "bridge.py"
    generation = runtime_module.generation
    assert Path(generation.__file__).resolve() == runtime_library / "generation.py"
    assert not generation.enabled({})
    assert generation.enabled({"operational_modem": True})
    control = importlib.import_module("kernel_control")
    assert Path(control.__file__).resolve() == runtime_library / "kernel_control.py"
    seen.append(True)


def forbidden(*args, **kwargs):
    raise AssertionError("Installed import check must not access hardware")


with tempfile.TemporaryDirectory() as directory:
    other = Path(directory)
    (other / "generation.py").write_text('raise RuntimeError("Wrong generation package")\n')
    (other / "kernel_control.py").write_text('raise RuntimeError("Wrong kernel decoder")\n')
    sys.path.insert(0, str(other))
    arguments = [
        str(output / "bin/oneplus8-voice-route"),
        "--qualification", str(other / "absent-qualification.json"),
        "--manifest", str(other / "absent-manifest.json"),
        "--uid", "1000", "--check",
    ]
    with (
        patch.object(sys, "argv", arguments),
        patch.object(main.os, "geteuid", return_value=0),
        patch.object(main, "Hardware", qualification),
        patch.object(subprocess, "run", forbidden),
        patch.object(subprocess, "Popen", forbidden),
        patch.object(main.socket, "socket", forbidden),
    ):
        assert main.main() == 0
    assert seen == [True]
    result = subprocess.run(
        [str(output / "bin/oneplus8-voice-route"), "--help"],
        cwd=other, capture_output=True, text=True, timeout=10, check=True,
    )
    assert "--qualification" in result.stdout

print("PASS: installed route consumer imports paired runtime, generation and kernel decoder")
