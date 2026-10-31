"""Check packaged isolated imports without accessing a modem or runtime state."""
import subprocess
import sys
from pathlib import Path

result = subprocess.run(
    [sys.argv[1], "--operational-transfer-child", "0", "01"],
    stdin=subprocess.DEVNULL, text=True, capture_output=True, timeout=5,
)
assert result.returncode == 1
assert "Invalid transfer child arguments" in result.stderr
assert "Traceback" not in result.stderr
print("PASS: installed isolated firmware worker imports and error handling")

library = Path(sys.argv[1]).parent.parent / "share/embedded-sdx55-boot"
result = subprocess.run(
    [sys.executable, "-I", "-B", "-c", """
import importlib
from pathlib import Path
import sys
library = Path(sys.argv[1]).resolve(strict=True)
sys.path.insert(0, str(library))
for name in ('boot', 'kernel_control', 'firmware', 'provider', 'recovery'):
    module = importlib.import_module(name)
    assert Path(module.__file__).resolve(strict=True) == library / (name + '.py')
assert sys.modules['provider'].boot is sys.modules['boot']
assert sys.modules['provider'].firmware is sys.modules['firmware']
assert sys.modules['recovery'].boot is sys.modules['boot']
""", str(library)], text=True, capture_output=True, timeout=5,
)
assert result.returncode == 0, result.stderr
print("PASS: installed isolated provider imports and shared module identities")

result = subprocess.run(
    [sys.argv[1], "--operational-action-child", "0", "recover", "01", "a" * 32],
    stdin=subprocess.DEVNULL, text=True, capture_output=True, timeout=5,
)
assert result.returncode == 1
assert "Invalid action child arguments" in result.stderr
assert "Traceback" not in result.stderr
print("PASS: installed isolated action worker imports and pre-effect argument guard")
