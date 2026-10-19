import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile

loader, applet, splash, reader, provider = sys.argv[1:]
results = []
marker = ('fixture-' + os.urandom(16).hex()).encode()

def run(name, mode, data, args=(), success=True, capture=False):
    p = subprocess.run([loader, applet, mode, *args], input=data,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
    # Report only the case name on failure, never the captured secret-bearing log.
    assert p.returncode == 0, (name, 'runtime failed', p.returncode)
    output = p.stdout
    assert marker not in output and data not in output if data else marker not in output, (name, 'secret in output')
    matches = re.findall(rb'^RESULT (.+)$', output, re.M)
    assert len(matches) == 1, (name, 'missing result')
    result = json.loads(matches[0])
    assert result['passed'] == success, (name, 'wrong outcome')
    if capture:
        captures = re.findall(rb'^CAPTURE (.+)$', output, re.M)
        assert len(captures) == 1, (name, 'missing capture')
        c = json.loads(captures[0])
        assert c['size'] == len(data) and c['sha256'] == hashlib.sha256(data).hexdigest(), (name, 'input altered')
        assert c['extra_stdin_fds'] == [] and c['arguments'] == ['literal;$()'], (name, 'argv/fd mismatch')
    if mode == 'luks':
        assert b'Wrong passphrase given' in output, (name, 'retry not exercised')
    results.append(dict(case=name, passed=True))
    print(json.dumps(results[-1]), flush=True)

for name, data in [
    ('empty-stdin', b''), ('text', marker),
    ('shell-metacharacters', marker + b" '-n -e $(touch /never) `id` \\n \t"),
    ('newlines', marker + b'\nsecond\r\n'),
    ('utf8', marker + ' café 🔐 日本語'.encode()),
    ('binary', marker + bytes(range(256))),
    ('maximum-size', marker + b'x' * (4096-len(marker))),
]:
    run(name, 'input', data, [sys.executable, reader, 'read', 'literal;$()'], capture=True)
run('child-exits-without-reading', 'input', marker, [sys.executable, reader, 'exit'], success=False)
run('child-signal', 'input', marker, [sys.executable, reader, 'signal'], success=False)
run('oversized-input-rejected', 'input', marker + b'x' * 4096, [sys.executable, reader, 'read'], success=False)
run('missing-command', 'input', marker, ['/no-such-mobile-input-command'], success=False)
run('malformed-and-unexpected-replies', 'reply', marker)
run('verbose-splash', 'splash', marker, [splash])

with tempfile.TemporaryDirectory(prefix='mobile-luks-input-', dir='/dev/shm') as directory:
    image = Path(directory) / 'fixture.luks'
    with image.open('wb') as f:
        f.truncate(32 * 1024 * 1024)
    # Weak PBKDF is only for this random, disposable RAM-backed test image.
    for name, key in [('luks-special-passphrase', marker + b" '\\ $()\nsecond\n"),
                      ('luks-binary-key', marker + b'\x00\xff\n')]:
        p = subprocess.run(['cryptsetup', 'luksFormat', '--type=luks2', '--batch-mode',
                            '--pbkdf=pbkdf2', '--pbkdf-force-iterations=1000',
                            '--key-file=-', str(image)], input=key, capture_output=True, timeout=30)
        assert p.returncode == 0, (name, 'fixture format failed')
        # JSON UI replies carry text; hardware-released binary keys use the
        # byte-exact input helper directly, without a JSON/UTF-8 round trip.
        run(name, 'binary-key' if name == 'luks-binary-key' else 'luks', key, [str(image)])

    key = marker + b' recovery passphrase'
    p = subprocess.run(['cryptsetup', 'luksFormat', '--type=luks2', '--batch-mode',
                        '--pbkdf=pbkdf2', '--pbkdf-force-iterations=1000',
                        '--key-file=-', str(image)], input=key, capture_output=True, timeout=30)
    assert p.returncode == 0, 'provider fixture format failed'
    receipt = Path(directory) / 'provider.json'
    for mode, success in [('success', True), ('failure-closed', False),
                          ('failure-fallback', True), ('success-empty', False),
                          ('success-regular', False), ('missing-fallback', True),
                          ('missing-closed', False), ('spaced-program', False)]:
        receipt.unlink(missing_ok=True)
        source = str(image) if mode.endswith('-fallback') else "/source;$(touch /never) 'literal'"
        run('provider-' + mode, 'provider', key,
            [mode, str(receipt), sys.executable, provider, source], success=success)
print(json.dumps(dict(passed=True, tests=len(results), architecture=platform.machine(),
    loader=loader, phone_operations=False, encrypted_phone=False)), flush=True)
