"""Check packaged isolated imports without accessing a modem or runtime state."""
import subprocess
import sys

result = subprocess.run(
    [sys.argv[1], "--operational-transfer-child", "0", "01"],
    stdin=subprocess.DEVNULL, text=True, capture_output=True, timeout=5,
)
assert result.returncode == 1
assert "Invalid transfer child arguments" in result.stderr
assert "Traceback" not in result.stderr
print("PASS: installed isolated firmware worker imports and error handling")
