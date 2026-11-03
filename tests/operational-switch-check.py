"""Execute the actual switch fragment against read-only mode-file fixtures."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

scripts = json.loads(Path(sys.argv[1]).read_text())
fixtures = Path(sys.argv[2])

def contents():
    return {str(p.relative_to(fixtures)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in fixtures.rglob('*') if p.is_file()}

before = contents()
count = 0
for name, script in scripts.items():
    for action in ('boot', 'check', 'switch', 'test', 'dry-activate'):
        result = subprocess.run([shutil.which('bash'), '-eu', script, 'new-system', action],
                                capture_output=True, text=True, timeout=5)
        expected = action == 'boot' or name == 'ready'
        assert (result.returncode == 0) == expected, (name, action, result.returncode)
        if not expected:
            assert 'matching boot mode' in result.stderr, (name, action)
        count += 1
assert contents() == before, 'The check changed the mode files'
print(f'PASS: {count} actual pre-switch mode checks; no mode writes')
