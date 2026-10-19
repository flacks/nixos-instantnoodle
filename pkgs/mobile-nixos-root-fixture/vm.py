"""Boot only disposable root fixtures in an isolated native x86 KVM guest."""
import json
import os
from pathlib import Path
import platform
import re
import selectors
import signal
import subprocess
import time

BASE_CMDLINE = ('console=ttyS0 panic=1 loglevel=4 root=/dev/mapper/mobile-root-fixture '
                'rootfstype=squashfs ro')


class GuestRejected(Exception):
    """An explicit rejection from the fixture initrd, not a harness failure."""


def interrupt_vm(command, pass_fds, phase):
    output = bytearray()
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          pass_fds=pass_fds) as proc, selectors.DefaultSelector() as selector:
        selector.register(proc.stdout, selectors.EVENT_READ)
        deadline = time.monotonic() + 90
        try:
            while time.monotonic() < deadline:
                if not selector.select(timeout=1):
                    continue
                chunk = os.read(proc.stdout.fileno(), 65536)
                if not chunk:
                    break
                output.extend(chunk)
                assert len(output) <= 4 * 1024**2, 'Unexpectedly large VM output'
                marker = re.search(rb'MOBILE_STATE_CHECKPOINT: (\{[^\r\n]+\})\r?\n', output)
                if marker:
                    checkpoint = json.loads(marker[1])
                    assert checkpoint['phase'] == phase
                    assert b'MOBILE_ROOT_PROOF:' not in output
                    proc.kill()
                    assert proc.wait(timeout=5) == -signal.SIGKILL
                    return dict(interrupted=True, vm_sigkill=True, checkpoint=checkpoint)
            raise AssertionError(('VM did not reach checkpoint', phase, output[-12000:].decode(errors='replace')))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=5)


def boot(disk, kernel, initrd, generation, root_hash, data_blocks, mode, reject=None, *,
         pass_fds=(), state_disk=None, state_action=None, crash_point=None):
    if not __debug__:
        raise RuntimeError('Fixture assertions must stay enabled')
    assert platform.machine() == 'x86_64' and os.access('/dev/kvm', os.R_OK | os.W_OK)
    assert re.fullmatch('[0-9a-f]{64}', root_hash)
    assert re.fullmatch(r'/nix/store/[0-9a-z]{32}-[^/ ]+/init', generation)
    assert 0 < data_blocks < 1000000
    assert mode in ('good', 'generation', 'shadow', 'shadow-store', 'shadow-nix', 'state')
    case = mode
    cmdline = (BASE_CMDLINE + ' init=' + generation +
               ' fixture.hash=' + root_hash +
               ' fixture.blocks=' + str(data_blocks) + ' fixture.mode=' + mode)
    if state_action is not None:
        assert state_action in ('seed', 'seed-hostile', 'seed-symlink', 'seed-counter-link',
                                'seed-bad-data', 'seed-bad-fs', 'unlock', 'wrong-key', 'recovery')
        cmdline += ' fixture.state_action=' + state_action
    else:
        assert state_disk is None
    if crash_point is not None:
        assert crash_point in ('written', 'file-synced', 'renamed', 'directory-synced')
        assert state_action == 'unlock' and state_disk is not None and reject is None
        cmdline += ' fixture.crash=' + crash_point
    command = ['qemu-system-x86_64', '-machine', 'q35,accel=kvm', '-cpu', 'host',
        '-m', '1536', '-smp', '2', '-nodefaults', '-display', 'none', '-serial', 'stdio',
        '-monitor', 'none', '-no-reboot', '-nic', 'none', '-kernel', str(kernel),
        '-initrd', str(initrd), '-append', cmdline,
        '-drive', 'if=none,id=root,format=raw,readonly=on,file=' + str(disk),
        '-device', 'virtio-blk-pci,drive=root']
    if state_disk is not None:
        command += ['-drive', 'if=none,id=state,format=raw,file=' + str(state_disk),
                    '-device', 'virtio-blk-pci,drive=state']
    if crash_point is not None:
        return interrupt_vm(command, pass_fds, crash_point)
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=90, pass_fds=pass_fds)
    except subprocess.TimeoutExpired as exc:
        raise AssertionError((case, 'VM timeout', (exc.stdout or b'')[-16000:].decode(errors='replace'))) from exc
    output = result.stdout + result.stderr
    assert result.returncode == 0, (case, result.returncode, output[-12000:])
    proofs = re.findall(r'MOBILE_ROOT_PROOF: (\{[^\r\n]+\})', output)
    if reject:
        assert not proofs and 'MOBILE_ROOT_REJECT: ' + reject in output, (case, output[-12000:])
    else:
        rejection = re.search(r'MOBILE_ROOT_REJECT: ([a-z-]+)', output)
        if not proofs and rejection:
            raise GuestRejected(rejection[1])
        assert len(proofs) == 1 and json.loads(proofs[0])['passed'], output[-12000:]
        assert not re.search(r"Activation script snippet .+ failed", output), output[-12000:]
    return json.loads(proofs[0]) if proofs else None
