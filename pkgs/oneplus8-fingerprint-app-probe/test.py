"""Exercise the actual caller; no hardware or proprietary firmware needed."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile

here = Path(__file__).parent
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def body(path):
    return '\n'.join(line for line in path.read_text().splitlines()
                     if not line.startswith('#include'))


harness = (here / 'test-harness.c').read_text()
harness = harness.replace('/* LIFECYCLE_HEADER */', body(here.parent / 'qseecom-app-lifecycle/lifecycle.h'))
harness = harness.replace('/* ACTUAL_CALLER */', body(here / 'probe.c'))
with tempfile.TemporaryDirectory(dir=os.environ.get('NIX_BUILD_TOP', '/dev/shm'),
                                 prefix='g5-caller-test-') as temp:
    code, binary = Path(temp) / 'test.c', Path(temp) / 'test'
    command = [os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall', '-Wextra', '-Werror',
               '-fsanitize=undefined', '-fno-sanitize-recover=all', str(code), '-o', str(binary)]
    env = dict(os.environ, TMPDIR=temp)
    code.write_text(harness)
    subprocess.run(command, env=env, check=True)
    subprocess.run([str(binary)], check=True)
    old = 'if (ret || out.completion != QCOM_QSEECOM_COMPLETED)\n\t\tgoto retain;'
    assert harness.count(old) == 1
    code.write_text(harness.replace(old, old.replace('goto retain;', 'goto clean;')))
    subprocess.run(command, env=env, check=True)
    result = subprocess.run([str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert result.returncode != 0, 'Failed-shutdown resource release escaped tests'
    print('Failed-shutdown lifetime mutation rejected')
    zero = '\tmemset(image, 0, G5_STAGING_SIZE);'
    assert harness.count(zero) == 1
    code.write_text(harness.replace(zero, ''))
    subprocess.run(command, env=env, check=True)
    result = subprocess.run([str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert result.returncode != 0, 'Uninitialized staging padding escaped tests'
    print('Uninitialized staging padding mutation rejected')

    # An uncertain command must keep all allocations and skip app shutdown.
    old = 'if (out.completion == QCOM_QSEECOM_UNRESOLVED) {\n\t\t\tret = command_result;'
    assert harness.count(old) == 1
    code.write_text(harness.replace(old, old.replace('out.completion == QCOM_QSEECOM_UNRESOLVED', 'false')))
    subprocess.run(command, env=env, check=True)
    result = subprocess.run([str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert result.returncode != 0, 'Shutdown after uncertain command escaped tests'
    print('Unresolved-command shutdown mutation rejected')

    # Omitting stock's write-suppression field must not pass the packet check.
    old = 'put_unaligned_le32(1, payload + 268);'
    assert harness.count(old) == 1
    code.write_text(harness.replace(old, 'put_unaligned_le32(0, payload + 268);'))
    subprocess.run(command, env=env, check=True)
    result = subprocess.run([str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert result.returncode != 0, 'Missing stock initialization flag escaped tests'
    print('Missing stock initialization flag mutation rejected')

    old = '{ 1002, 101, 80, "frame-read", &capture }'
    assert harness.count(old) == 1
    code.write_text(harness.replace(old, '{ 1002, 102, 80, "frame-read", &capture }'))
    subprocess.run(command, env=env, check=True)
    result = subprocess.run([str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert result.returncode != 0, 'Substituting mask calculation for a frame read escaped tests'
    print('Wrong frame-read command mutation rejected')

    old = '{ 1001, 0, 40, "algorithm-initialize", &algorithm }'
    assert harness.count(old) == 1
    code.write_text(harness.replace(old, '{ 1002, 0, 40, "algorithm-initialize", &algorithm }'))
    subprocess.run(command, env=env, check=True)
    result = subprocess.run([str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert result.returncode != 0, 'Confusing sensor and algorithm modules escaped tests'
    print('Wrong algorithm module mutation rejected')
