"""Physical diagnostic only; record a bounded result on the old data volume."""
import contextlib
import io
import json
import os
from pathlib import Path
import platform
import re
import runpy
import selectors
import subprocess
import sys
import time
import traceback


def bounded_command(args, timeout=3, limit=8192):
    """Never let a stuck manager or excessive journal output prevent a receipt."""
    deadline = time.monotonic() + timeout
    output = bytearray()
    complete = False
    with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          env={'LC_ALL': 'C', 'SYSTEMD_COLORS': '0'}) as process:
        try:
            with selectors.DefaultSelector() as selector:
                selector.register(process.stdout, selectors.EVENT_READ)
                while len(output) < limit and time.monotonic() < deadline:
                    if not selector.select(max(0, deadline - time.monotonic())):
                        break
                    chunk = os.read(process.stdout.fileno(), min(4096, limit - len(output)))
                    if not chunk:
                        process.wait(timeout=max(0.001, deadline - time.monotonic()))
                        complete = True
                        break
                    output.extend(chunk)
        except subprocess.TimeoutExpired:
            pass
        finally:
            if process.poll() is None:
                process.kill()
            process.wait()
    return dict(output=output.decode(errors='replace'), returncode=process.returncode,
                complete=complete)


def collect_systemd(systemctl, journalctl):
    result = {'passed': False, 'failed_units': [], 'journals': {}}
    deadline = time.monotonic() + 20

    def capture(args):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return dict(output='', returncode=None, complete=False)
        return bounded_command(args, timeout=min(3, remaining))

    try:
        result['state'] = capture([systemctl, 'is-system-running'])
        failed = capture([systemctl, '--failed', '--all', '--plain', '--no-legend',
                          '--no-pager', 'list-units'])
        result['failed_unit_capture'] = failed
        assert failed['complete'] and failed['returncode'] == 0, 'failed-unit capture incomplete'
        units = [line.split()[0] for line in failed['output'].splitlines() if line.strip()]
        assert all(re.fullmatch(r'[A-Za-z0-9_.@:\\-]+', unit) for unit in units), 'invalid unit name'
        result['failed_units'] = units
        result['jobs'] = capture([systemctl, '--no-pager', '--plain', 'list-jobs'])
        for unit in units[:8]:
            result['journals'][unit] = capture([journalctl, '--boot=0', '--no-pager',
                '--output=short-monotonic', '--lines=30', '--unit=' + unit])
        result['journal_units_omitted'] = max(0, len(units) - 8)
        # Include activation messages even if no failed service describes them.
        result['boot_warnings'] = capture([journalctl, '--boot=0', '--no-pager',
            '--output=short-monotonic', '--lines=40', '--priority=warning'])
        state = result['state']
        result['passed'] = (not units and state['complete'] and
                            state['returncode'] == 0 and state['output'].strip() == 'running')
    except Exception:
        result['error'] = traceback.format_exc(limit=4)
    return result


def save_report(result):
    # The caller moves the old root here solely for image backing and this
    # diagnostic receipt. No startup configuration is read from it. Exclusive
    # no-follow creation prevents replacing an existing file or symlink.
    fd = os.open('/run/mobile-physical-media', os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        report = os.open('mobile-physical-root-report.json',
                         os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                         0o600, dir_fd=fd)
        with os.fdopen(report, 'w') as stream:
            json.dump(result, stream, indent=2)
            stream.write('\n')
            stream.flush()
            os.fsync(stream.fileno())
        os.fsync(fd)
    finally:
        os.close(fd)


def main():
    result = dict(passed=False, root_proof_passed=False, physical_pid1=True,
                  running_boot_authenticated=False)
    output = io.StringIO()
    try:
        assert platform.machine() == 'aarch64'
        assert not Path('/run/systemd/container').exists()
        assert not Path('/old-root-only').exists()
        assert not Path('/init').exists()
        marker = json.loads(Path('/run/mobile-physical-handoff.json').read_text())
        assert marker['boot_id'] == Path('/proc/sys/kernel/random/boot_id').read_text().strip()
        assert marker['pid_namespace'] == os.readlink('/proc/1/ns/pid')
        assert marker['recovery_verified'] and marker['real_udev']
        env = Path('/proc/1/environ').read_bytes().split(b'\0')
        forbidden = {b'LD_LIBRARY_PATH', b'LD_PRELOAD', b'ENV', b'BASH_ENV',
                     b'GCONV_PATH', b'LOCPATH', b'GLIBC_TUNABLES', b'container'}
        assert not any(v.split(b'=', 1)[0] in forbidden for v in env)
        with contextlib.redirect_stdout(output):
            runpy.run_path(sys.argv[1], run_name='__main__')
        result.update(root_proof_passed=True, handoff=marker, proof=output.getvalue())
    except BaseException:
        result['error'] = traceback.format_exc(limit=8)
    result['systemd'] = collect_systemd(sys.argv[2], sys.argv[3])
    result['passed'] = result['root_proof_passed'] and result['systemd']['passed']
    save_report(result)
    print('MOBILE_PHYSICAL_ROOT_PROOF: ' + json.dumps(result), flush=True)
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    sys.exit(main())
