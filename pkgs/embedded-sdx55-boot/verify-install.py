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
for name in ('boot', 'kernel_control', 'firmware', 'provider', 'recovery', 'services',
             'coordinator', 'discovery', 'readiness', 'voice_generation'):
    module = importlib.import_module(name)
    assert Path(module.__file__).resolve(strict=True) == library / (name + '.py')
assert sys.modules['provider'].boot is sys.modules['boot']
assert sys.modules['provider'].firmware is sys.modules['firmware']
assert sys.modules['recovery'].boot is sys.modules['boot']
assert sys.modules['services'].boot is sys.modules['boot']
assert sys.modules['services'].provider is sys.modules['provider']
assert sys.modules['services'].recovery is sys.modules['recovery']
assert issubclass(sys.modules['services'].ServiceJournal, sys.modules['recovery'].ActionJournal)
assert issubclass(sys.modules['coordinator'].CoordinatorJournal, sys.modules['services'].ServiceJournal)
assert sys.modules['coordinator'].boot is sys.modules['boot']
""", str(library)], text=True, capture_output=True, timeout=5,
)
assert result.returncode == 0, result.stderr
print("PASS: installed isolated provider imports and shared module identities")
print("PASS: installed isolated service imports and shared journal identity")

result = subprocess.run(
    [sys.argv[1], "--operational-action-child", "0", "recover", "01", "a" * 32],
    stdin=subprocess.DEVNULL, text=True, capture_output=True, timeout=5,
)
assert result.returncode == 1
assert "Invalid action child arguments" in result.stderr
assert "Traceback" not in result.stderr
print("PASS: installed isolated action worker imports and pre-effect argument guard")

result = subprocess.run(
    [sys.argv[1], "--operational-service-gate", "reboot.target"],
    stdin=subprocess.DEVNULL, text=True, capture_output=True, timeout=5,
)
assert result.returncode == 1
assert "Invalid service gate arguments" in result.stderr
assert "Traceback" not in result.stderr
print("PASS: installed isolated service gate rejects invalid units before state access")

result = subprocess.run([sys.argv[1], "--operational-coordinator", "unexpected"],
                        stdin=subprocess.DEVNULL, text=True, capture_output=True, timeout=5)
assert result.returncode == 1 and "Invalid coordinator arguments" in result.stderr
assert "Traceback" not in result.stderr
print("PASS: installed isolated coordinator rejects invalid arguments before state access")

result = subprocess.run(
    [sys.executable, "-I", "-B", "-c", """
from pathlib import Path
import subprocess
import sys
sys.path.insert(0, sys.argv[1])
import readiness
reader = Path(readiness.IMSA_STATUS)
assert reader.is_absolute() and '@' not in str(reader) and reader.is_file()
result = subprocess.run([str(reader)], capture_output=True, text=True, timeout=5)
assert result.returncode == 2 and result.stderr.startswith('Usage: oneplus8-imsa-bound-status ')
""", str(library)], text=True, capture_output=True, timeout=10,
)
assert result.returncode == 0, result.stderr
print("PASS: installed readiness resolves the bound IMS reader and its no-device argument guard")
