"""Run the actual lifecycle code and patched SCM call through mock outcomes."""
from pathlib import Path
import os
import runpy
import resource
import subprocess
import sys
import tempfile

here = Path(__file__).parent
kernel = Path(sys.argv[1])
patch = runpy.run_path(str(here / 'patch.py'))['patch']
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def without_includes(text):
    return '\n'.join(line for line in text.splitlines() if not line.startswith('#include'))


with tempfile.TemporaryDirectory(dir=os.environ.get('NIX_BUILD_TOP', '/dev/shm'),
                                 prefix='qseecom-lifecycle-test-') as temp:
    temp = Path(temp)
    target = temp / 'drivers/firmware/qcom/qcom_scm.c'
    target.parent.mkdir(parents=True)
    (temp / 'include/linux/firmware/qcom').mkdir(parents=True)
    original = (kernel / 'drivers/firmware/qcom/qcom_scm.c').read_text()
    target.write_text(original)
    patch(temp, here)
    patched = target.read_text()
    start = patched.index('static int __qcom_scm_qseecom_call(')
    end = patched.index('\n#include "qseecom_lifecycle.c"', start)
    low_level = patched[start:end]
    assert low_level.count('static int ') == 1
    harness = (here / 'test-harness.c').read_text()
    scm_header = (kernel / 'drivers/firmware/qcom/qcom_scm.h').read_text()
    macro_start = scm_header.index('enum qcom_scm_arg_types {')
    macro_end = scm_header.index('/**\n * struct qcom_scm_desc', macro_start)
    harness = harness.replace('/* ACTUAL_ARGUMENT_MACROS */', scm_header[macro_start:macro_end])
    harness = harness.replace('/* COMMAND_TESTS */', (here / 'send-tests.c').read_text())
    harness = harness.replace('/* LISTENER_TESTS */', (here / 'listener-tests.c').read_text())

    harness = harness.replace('/* LIFECYCLE_HEADER */', without_includes((here / 'lifecycle.h').read_text()))
    harness = harness.replace('/* ACTUAL_LOW_LEVEL_CALL */', low_level)
    harness = harness.replace('/* LIFECYCLE_SOURCE */', without_includes((here / 'lifecycle.c').read_text()))
    code, binary = temp / 'test.c', temp / 'test'
    code.write_text(harness)
    env = dict(os.environ, TMPDIR=str(temp))
    command = [os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall', '-Wextra', '-Werror',
               '-fsanitize=undefined', '-fno-sanitize-recover=all', str(code), '-o', str(binary)]
    subprocess.run(command, env=env, check=True)
    subprocess.run([str(binary)], check=True)
    # Prove the test catches the lifetime regression we are preventing.
    mutation = harness.replace('out->completion = QCOM_QSEECOM_UNRESOLVED;',
                               'out->completion = QCOM_QSEECOM_COMPLETED;', 1)
    assert mutation != harness
    code.write_text(mutation)
    subprocess.run(command, env=env, check=True)
    result = subprocess.run([str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert result.returncode != 0, 'Unresolved-buffer-release mutation escaped the tests'
    print('Ownership regression mutation rejected')

    for old, replacement, label in (
        ('nested[i].last >= U32_MAX ||', '', 'Truncated nested address'),
        ('memset(whitelist, 0, QCOM_QSEECOM_WHITELIST_SIZE);',
         '(void)whitelist;', 'Stale whitelist padding'),
        ('if (!ret || outcome->completion == QCOM_QSEECOM_UNRESOLVED)',
         'if (!ret)', 'Unresolved listener registration released'),
        ('if (!ret) {\n\t\tqseecom_listeners[slot] = NULL;',
         'if (ret <= 0) {\n\t\tqseecom_listeners[slot] = NULL;',
         'Failed listener deregistration released'),
        ('reply.args[1] = listener->service(listener) ? 1 : 0;',
         'listener->service(listener); reply.args[1] = 0;',
         'Failed callback acknowledged as success'),
    ):
        mutation = harness.replace(old, replacement, 1)
        assert mutation != harness
        code.write_text(mutation)
        subprocess.run(command, env=env, check=True)
        result = subprocess.run([str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        assert result.returncode != 0, label + ' mutation escaped the tests'
        print(label + ' mutation rejected')
