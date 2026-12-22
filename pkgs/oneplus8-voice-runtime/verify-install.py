"""Verify installed import and wrapper boundaries without accessing hardware."""

import importlib
from pathlib import Path
import subprocess
import sys

output = Path(sys.argv[1]).resolve(strict=True)
library = output / "share/oneplus8-voice-runtime"
sys.path.insert(0, str(library))
for name in ("runtime", "prepare", "generation", "kernel_control", "audio_owner"):
    module = importlib.import_module(name)
    assert Path(module.__file__).resolve(strict=True) == library / (name + ".py")
generation = sys.modules["generation"]
assert not generation.enabled({})
assert generation.enabled(dict(operational_modem=True))
for name in ("oneplus8-voice-runtime", "oneplus8-voice-prepare"):
    result = subprocess.run([str(output / "bin" / name), "--help"],
                            capture_output=True, text=True, timeout=10, check=True)
    assert "--qualification" in result.stdout
print("PASS: installed voice generation imports and both wrapper entries")
